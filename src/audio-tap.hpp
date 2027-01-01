/*
DragonCast - multistreaming plugin for OBS Studio
Copyright (C) 2026 RedDragonNode

This program is free software; you can redistribute it and/or modify
it under the terms of the GNU General Public License as published by
the Free Software Foundation; either version 2 of the License, or
(at your option) any later version.
*/

#pragma once

#include <obs.h>
#include <media-io/audio-io.h>

#include <deque>
#include <mutex>

/* The sound of one audio source, as it is heard in the OBS mixer (after
 * filters, fader and mute), as an own audio output. An audio encoder fed by
 * it records just this source, without touching the source's track routing.
 *
 * Samples are placed by their timestamps and handed out with a fixed delay,
 * so that the encoded audio carries real timestamps and stays in sync with
 * the video. */
class SourceAudioTap {
public:
	/* nullptr if the audio output could not be opened */
	static SourceAudioTap *Create(obs_source_t *source, const char *name);
	~SourceAudioTap();

	audio_t *Audio() const { return audio; }

	SourceAudioTap(const SourceAudioTap &) = delete;
	SourceAudioTap &operator=(const SourceAudioTap &) = delete;

private:
	SourceAudioTap() = default;

	uint64_t SystemTime(uint64_t timestamp, uint32_t frames);
	static void OnCapture(void *param, obs_source_t *source, const struct audio_data *data, bool muted);
	static bool OnInput(void *param, uint64_t startTs, uint64_t endTs, uint64_t *newTs, uint32_t mixers,
			    struct audio_output_data *mixes);

	obs_weak_source_t *weakSource = nullptr;
	audio_t *audio = nullptr;

	std::mutex mutex;
	std::deque<float> buffer[MAX_AUDIO_CHANNELS];
	uint64_t bufferTs = 0; /* timestamp of the first buffered sample */
	uint64_t clockOffset = 0;
	uint64_t nextTs = 0; /* expected in the clock of the source, 0 = no audio yet */
	size_t channels = 2;
	uint32_t rate = 48000;
};
