/*
DragonCast - multistreaming plugin for OBS Studio
Copyright (C) 2026 RedDragonNode

This program is free software; you can redistribute it and/or modify
it under the terms of the GNU General Public License as published by
the Free Software Foundation; either version 2 of the License, or
(at your option) any later version.
*/

#include "audio-tap.hpp"

#include <util/platform.h>

#include <algorithm>
#include <cstdint>

/* How far behind real time the audio is handed out. Sources deliver their
 * audio a little late; this has to cover that, the timestamps keep it in
 * sync with the video anyway. */
static constexpr uint64_t kDelayNs = 300000000ULL;
/* Larger timestamp jumps restart the buffer instead of being bridged. The same
 * limit as in libobs: otherwise the track drifts apart from OBS' own tracks. */
static constexpr uint64_t kJumpNs = 70000000ULL;
/* Time stamps this far from the system clock, or from what should come next,
 * belong to another clock (the same limit as in libobs) */
static constexpr uint64_t kOtherClockNs = 2000000000ULL;
/* Never keep more than this much audio */
static constexpr uint64_t kMaxBufferNs = 3000000000ULL;

SourceAudioTap *SourceAudioTap::Create(obs_source_t *source, const char *name)
{
	struct obs_audio_info oai;
	if (!source || !obs_get_audio_info(&oai))
		return nullptr;

	auto *tap = new SourceAudioTap();
	tap->rate = oai.samples_per_sec;
	tap->channels = std::min<size_t>(get_audio_channels(oai.speakers), MAX_AUDIO_CHANNELS);

	struct audio_output_info info = {};
	info.name = name;
	info.samples_per_sec = oai.samples_per_sec;
	info.format = AUDIO_FORMAT_FLOAT_PLANAR;
	info.speakers = oai.speakers;
	info.input_callback = OnInput;
	info.input_param = tap;

	if (audio_output_open(&tap->audio, &info) != AUDIO_OUTPUT_SUCCESS) {
		delete tap;
		return nullptr;
	}

	tap->weakSource = obs_source_get_weak_source(source);
	obs_source_add_audio_capture_callback(source, OnCapture, tap);
	return tap;
}

SourceAudioTap::~SourceAudioTap()
{
	if (weakSource) {
		obs_source_t *source = obs_weak_source_get_source(weakSource);
		if (source)
			obs_source_remove_audio_capture_callback(source, OnCapture, this);
		obs_source_release(source);
		obs_weak_source_release(weakSource);
	}
	/* Stops the audio thread: no OnInput after this */
	if (audio)
		audio_output_close(audio);
}

static uint64_t Distance(uint64_t a, uint64_t b)
{
	return a > b ? a - b : b - a;
}

/* Microphones use the system clock, media files and some devices their own one.
 * libobs converts the time stamps for its mix, but hands out the original ones. */
uint64_t SourceAudioTap::SystemTime(uint64_t timestamp, uint32_t frames)
{
	const uint64_t now = os_gettime_ns();
	if (Distance(timestamp, now) < kOtherClockNs)
		clockOffset = 0;
	else if (!nextTs || Distance(timestamp, nextTs) > kOtherClockNs)
		clockOffset = now - timestamp;
	nextTs = timestamp + audio_frames_to_ns(rate, frames);
	return timestamp + clockOffset;
}

void SourceAudioTap::OnCapture(void *param, obs_source_t *source, const struct audio_data *data, bool muted)
{
	auto *self = static_cast<SourceAudioTap *>(param);
	if (!data || !data->frames)
		return;

	/* As heard in the mixer: fader and mute applied, sync offset included */
	const float volume = muted ? 0.0f : obs_source_get_volume(source);
	const uint64_t offset = (uint64_t)obs_source_get_sync_offset(source);

	std::lock_guard<std::mutex> lock(self->mutex);
	const uint64_t ts = self->SystemTime(data->timestamp, data->frames) + offset;

	const size_t buffered = self->buffer[0].size();
	if (buffered == 0) {
		self->bufferTs = ts;
	} else {
		const uint64_t expected = self->bufferTs + audio_frames_to_ns(self->rate, buffered);
		if (Distance(ts, expected) > kJumpNs) {
			for (size_t ch = 0; ch < self->channels; ch++)
				self->buffer[ch].clear();
			self->bufferTs = ts;
		}
	}

	for (size_t ch = 0; ch < self->channels; ch++) {
		const float *in = reinterpret_cast<const float *>(data->data[ch]);
		std::deque<float> &out = self->buffer[ch];
		if (!in) {
			out.insert(out.end(), data->frames, 0.0f);
			continue;
		}
		for (uint32_t i = 0; i < data->frames; i++)
			out.push_back(in[i] * volume);
	}

	/* Nobody reads (encoder not started yet): keep only the newest audio */
	const size_t maxFrames = (size_t)ns_to_audio_frames(self->rate, kMaxBufferNs);
	if (self->buffer[0].size() > maxFrames) {
		const size_t drop = self->buffer[0].size() - maxFrames;
		for (size_t ch = 0; ch < self->channels; ch++)
			self->buffer[ch].erase(self->buffer[ch].begin(), self->buffer[ch].begin() + (ptrdiff_t)drop);
		self->bufferTs += audio_frames_to_ns(self->rate, drop);
	}
}

bool SourceAudioTap::OnInput(void *param, uint64_t startTs, uint64_t, uint64_t *newTs, uint32_t,
			     struct audio_output_data *mixes)
{
	auto *self = static_cast<SourceAudioTap *>(param);
	const size_t frames = AUDIO_OUTPUT_FRAMES;

	/* The window handed out now lies kDelayNs in the past */
	const uint64_t windowTs = startTs > kDelayNs ? startTs - kDelayNs : 0;
	*newTs = windowTs;

	std::lock_guard<std::mutex> lock(self->mutex);

	const size_t buffered = self->buffer[0].size();
	if (buffered == 0)
		return true; /* silence (the mix buffers are already cleared) */

	/* Where the window starts relative to the first buffered sample */
	size_t skip = 0;   /* buffered samples older than the window */
	size_t outPos = 0; /* silence at the start of the window */
	if (windowTs >= self->bufferTs)
		skip = (size_t)ns_to_audio_frames(self->rate, windowTs - self->bufferTs);
	else
		outPos = (size_t)ns_to_audio_frames(self->rate, self->bufferTs - windowTs);

	if (outPos >= frames)
		return true; /* the buffered audio starts after this window */

	skip = std::min(skip, buffered);
	const size_t copy = std::min(frames - outPos, buffered - skip);

	for (size_t ch = 0; ch < self->channels; ch++) {
		std::deque<float> &in = self->buffer[ch];
		float *out = mixes[0].data[ch];
		if (out)
			std::copy(in.begin() + (ptrdiff_t)skip, in.begin() + (ptrdiff_t)(skip + copy), out + outPos);
		in.erase(in.begin(), in.begin() + (ptrdiff_t)(skip + copy));
	}

	/* The rest of the buffer continues right after this window */
	self->bufferTs = windowTs + audio_frames_to_ns(self->rate, frames);
	return true;
}
