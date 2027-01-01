/*
DragonCast - multistreaming plugin for OBS Studio
Copyright (C) 2026 RedDragonNode

This program is free software; you can redistribute it and/or modify
it under the terms of the GNU General Public License as published by
the Free Software Foundation; either version 2 of the License, or
(at your option) any later version.
*/

#include "stream-target.hpp"
#include "canvas-manager.hpp"
#include "audio-tap.hpp"

#include <obs-module.h>

#include <QMap>
#include <QStringList>
#include <obs-frontend-api.h>
#include <plugin-support.h>

#include <util/platform.h>
#include <util/threading.h>

#include <QCoreApplication>
#include <QMetaObject>
#include <QPointer>
#include <QTimer>
#include <util/config-file.h>
#include <QRegularExpression>

#include <atomic>
#include <functional>
#include <cstring>
#include <system_error>
#include <thread>
#include <utility>

/* Weak references to the encoders shared on extra canvases (see StartNow) */
struct SharedEncoders {
	obs_weak_encoder_t *video = nullptr;
	obs_weak_encoder_t *audio = nullptr;
	int users = 0;
};

static QMap<QString, SharedEncoders> &SharedEncoderPool()
{
	static QMap<QString, SharedEncoders> pool;
	return pool;
}

/* After the last user nobody may join any more: the encoder is about to end */
void StreamTarget::LeaveSharedEncoders()
{
	auto &pool = SharedEncoderPool();
	const auto it = pool.find(sharedKey);
	sharedKey.clear();
	if (it == pool.end() || --it->users > 0)
		return;
	obs_weak_encoder_release(it->video);
	obs_weak_encoder_release(it->audio);
	pool.erase(it);
}

/* Audio taps whose encoder may still exist: closed once it is destroyed */
struct RetiredTap {
	SourceAudioTap *tap;
	obs_weak_encoder_t *encoder;
};

static QList<RetiredTap> &RetiredTaps()
{
	static QList<RetiredTap> list;
	return list;
}

static void CloseRetiredTaps()
{
	auto &list = RetiredTaps();
	for (int i = list.size() - 1; i >= 0; i--) {
		obs_encoder_t *encoder = obs_weak_encoder_get_encoder(list[i].encoder);
		if (encoder) {
			obs_encoder_release(encoder);
			continue;
		}
		obs_weak_encoder_release(list[i].encoder);
		delete list[i].tap;
		list.removeAt(i);
	}
	if (!list.isEmpty())
		QTimer::singleShot(500, qApp, CloseRetiredTaps);
}

static void RetireTap(SourceAudioTap *tap, obs_encoder_t *encoder)
{
	RetiredTaps().append({tap, obs_encoder_get_weak_encoder(encoder)});
	QTimer::singleShot(0, qApp, CloseRetiredTaps);
}

/* What a stopped target leaves behind is freed on a thread of its own: freeing
 * the output waits until libobs has ended the encoder, and NVIDIA's driver was
 * seen to take over a minute for that. On the UI thread, OBS' window would stand
 * still for that time. One thread each, so that a slow one holds up no other.
 * The list itself is only used on the UI thread. */
struct Ending {
	QString name;
	QString encoderId; /* empty: uses OBS' encoder, which goes on */
	QString canvasUuid;
	bool obsStream = false; /* may be connected to any canvas */
	uint64_t since = os_gettime_ns();
	int nextReport = 10; /* seconds */
	std::atomic<bool> done{false};
	std::thread thread;

	double Seconds() const { return (double)(os_gettime_ns() - since) / 1000000000.0; }
};

static QList<Ending *> &Endings()
{
	static QList<Ending *> list;
	return list;
}

/* Endings that OBS did not wait for any longer */
static QList<Ending *> &AbandonedEndings()
{
	static QList<Ending *> list;
	return list;
}

bool StreamTarget::EndingsAbandoned()
{
	for (const Ending *ending : AbandonedEndings())
		if (!ending->done)
			return true;
	return false;
}

static void CollectEndings()
{
	auto &list = Endings();
	for (int i = list.size() - 1; i >= 0; i--) {
		Ending *ending = list[i];
		const double seconds = ending->Seconds();
		if (ending->done) {
			ending->thread.join();
			obs_log(LOG_INFO, "Destination '%s': encoder and connection freed after %.1f s",
				ending->name.toUtf8().constData(), seconds);
			delete ending;
			list.removeAt(i);
		} else if (seconds >= ending->nextReport) {
			obs_log(LOG_WARNING, "Destination '%s': its encoder is still ending after %d s",
				ending->name.toUtf8().constData(), (int)seconds);
			ending->nextReport = ending->nextReport < 30 ? 30 : ending->nextReport + 30;
		}
	}
}

static void WatchEndings()
{
	static bool scheduled = false;
	if (scheduled)
		return;
	scheduled = true;
	QTimer::singleShot(100, qApp, []() {
		scheduled = false;
		CollectEndings();
		if (!Endings().isEmpty())
			WatchEndings();
	});
}

/* A new encoder would wait in the driver for the one that is ending */
static bool EncoderStillEnding(const QString &encoderId)
{
	const QString nvenc = QStringLiteral("nvenc");
	for (const Ending *ending : Endings())
		if (!ending->done && (ending->encoderId == encoderId ||
				      (ending->encoderId.contains(nvenc) && encoderId.contains(nvenc))))
			return true;
	return false;
}

bool StreamTarget::EndingOnCanvas(const QString &canvasUuid)
{
	for (const Ending *ending : Endings())
		if (!ending->done && (ending->obsStream || ending->canvasUuid == canvasUuid))
			return true;
	return false;
}

/* Takes over the ending. Without a thread it is freed right here. */
static void FreeInBackground(Ending *ending, const std::function<void()> &release)
{
	try {
		ending->thread = std::thread([release, ending]() {
			os_set_thread_name("dragoncast: end destination");
			release();
			ending->done = true;
		});
	} catch (const std::system_error &) {
		delete ending;
		release();
		return;
	}
	Endings().append(ending);
	WatchEndings();
}

void StreamTarget::EndObsStream(obs_output_t *obsOutput)
{
	auto *ending = new Ending();
	ending->name = QStringLiteral("OBS");
	ending->obsStream = true;
	if (const obs_encoder_t *encoder = obs_output_get_video_encoder(obsOutput))
		ending->encoderId = QString::fromUtf8(obs_encoder_get_id(encoder));
	FreeInBackground(ending, [obsOutput]() { obs_output_release(obsOutput); });
}

void StreamTarget::WaitForMainVideo(int maxSeconds)
{
	const auto busy = []() {
		for (const Ending *ending : Endings())
			if (!ending->done)
				return obs_video_active();
		return false;
	};
	const uint64_t start = os_gettime_ns();
	while (busy() && os_gettime_ns() - start < (uint64_t)maxSeconds * 1000000000ULL)
		os_sleep_ms(5);
}

void StreamTarget::FinishEndings(int maxSeconds)
{
	const uint64_t start = os_gettime_ns();
	while (!Endings().isEmpty() && os_gettime_ns() - start < (uint64_t)maxSeconds * 1000000000ULL) {
		CollectEndings();
		if (!Endings().isEmpty())
			os_sleep_ms(10);
	}
	/* Hopeless: leave them alone instead of keeping OBS from closing */
	for (Ending *ending : Endings()) {
		obs_log(LOG_WARNING, "Destination '%s': its encoder did not end, OBS closes without waiting any longer",
			ending->name.toUtf8().constData());
		ending->thread.detach();
	}
	AbandonedEndings() += Endings();
	Endings().clear();
	CloseRetiredTaps();
}

static QString T(const char *key)
{
	return QString::fromUtf8(obs_module_text(key));
}

/* ------------------------------------------------------------------------- */

static obs_data_t *CopyData(obs_data_t *src)
{
	obs_data_t *copy = obs_data_create();
	if (src)
		obs_data_apply(copy, src);
	return copy;
}

TargetConfig::TargetConfig()
	: serviceSettings(obs_data_create()),
	  videoSettings(obs_data_create()),
	  audioSettings(obs_data_create())
{
}

TargetConfig::TargetConfig(const TargetConfig &other)
	: kind(other.kind),
	  id(other.id),
	  name(other.name),
	  autoStart(other.autoStart),
	  serviceType(other.serviceType),
	  serviceSettings(CopyData(other.serviceSettings)),
	  canvasUuid(other.canvasUuid),
	  customEncoder(other.customEncoder),
	  videoEncoder(other.videoEncoder),
	  videoSettings(CopyData(other.videoSettings)),
	  audioEncoder(other.audioEncoder),
	  audioSettings(CopyData(other.audioSettings)),
	  audioTrack(other.audioTrack),
	  audioTracks(other.audioTracks),
	  audioSources(other.audioSources),
	  rescale(other.rescale),
	  width(other.width),
	  height(other.height),
	  recordPath(other.recordPath),
	  recordFormat(other.recordFormat),
	  recordNoSpace(other.recordNoSpace),
	  recordFilenameFormat(other.recordFilenameFormat),
	  recordMuxerSettings(other.recordMuxerSettings)
{
}

TargetConfig &TargetConfig::operator=(const TargetConfig &other)
{
	if (this == &other)
		return *this;
	TargetConfig copy(other);
	std::swap(kind, copy.kind);
	std::swap(id, copy.id);
	std::swap(name, copy.name);
	std::swap(autoStart, copy.autoStart);
	std::swap(serviceType, copy.serviceType);
	std::swap(serviceSettings, copy.serviceSettings);
	std::swap(canvasUuid, copy.canvasUuid);
	std::swap(customEncoder, copy.customEncoder);
	std::swap(videoEncoder, copy.videoEncoder);
	std::swap(videoSettings, copy.videoSettings);
	std::swap(audioEncoder, copy.audioEncoder);
	std::swap(audioSettings, copy.audioSettings);
	std::swap(audioTrack, copy.audioTrack);
	std::swap(audioTracks, copy.audioTracks);
	std::swap(audioSources, copy.audioSources);
	std::swap(rescale, copy.rescale);
	std::swap(width, copy.width);
	std::swap(height, copy.height);
	std::swap(recordPath, copy.recordPath);
	std::swap(recordFormat, copy.recordFormat);
	std::swap(recordNoSpace, copy.recordNoSpace);
	std::swap(recordFilenameFormat, copy.recordFilenameFormat);
	std::swap(recordMuxerSettings, copy.recordMuxerSettings);
	return *this;
}

TargetConfig::~TargetConfig()
{
	obs_data_release(serviceSettings);
	obs_data_release(videoSettings);
	obs_data_release(audioSettings);
}

bool IsKickTarget(obs_data_t *serviceSettings)
{
	if (strcmp(obs_data_get_string(serviceSettings, "dragoncast_service"), "kick") == 0)
		return true;
	const QString server = QString::fromUtf8(obs_data_get_string(serviceSettings, "server"));
	return server.contains(QStringLiteral("fa723fc1b171.global-contribute.live-video.net"), Qt::CaseInsensitive) &&
	       !obs_data_get_bool(serviceSettings, "use_auth");
}

QString TargetConfig::ServerUrl() const
{
	return QString::fromUtf8(obs_data_get_string(serviceSettings, "server"));
}

QString TargetConfig::ServiceName() const
{
	if (serviceType == QStringLiteral("rtmp_custom"))
		return IsKickTarget(serviceSettings) ? QStringLiteral("Kick") : T("Service.Custom");
	return QString::fromUtf8(obs_data_get_string(serviceSettings, "service"));
}

QString TargetConfig::FormatName() const
{
	static const struct {
		const char *id;
		const char *text;
	} formats[] = {
		{"hybrid_mp4", "Format.HybridMp4"},
		{"mkv", "Format.Mkv"},
		{"mp4", "Format.Mp4"},
		{"fragmented_mp4", "Format.FragMp4"},
		{"mov", "Format.Mov"},
		{"fragmented_mov", "Format.FragMov"},
		{"flv", "Format.Flv"},
		{"mpegts", "Format.Ts"},
	};
	for (const auto &f : formats)
		if (recordFormat == QLatin1String(f.id))
			return T(f.text);
	return recordFormat;
}

static obs_data_t *GetObjOrEmpty(obs_data_t *data, const char *name)
{
	obs_data_t *obj = obs_data_get_obj(data, name);
	return obj ? obj : obs_data_create();
}

void TargetConfig::Load(obs_data_t *data)
{
	obs_data_set_default_string(data, "video_encoder", "obs_x264");
	obs_data_set_default_string(data, "audio_encoder", "ffmpeg_aac");
	obs_data_set_default_int(data, "audio_track", 1);
	obs_data_set_default_int(data, "width", 1280);
	obs_data_set_default_int(data, "height", 720);

	obs_data_set_default_string(data, "kind", "stream");
	kind = QString::fromUtf8(obs_data_get_string(data, "kind"));
	if (kind != QStringLiteral("record"))
		kind = QStringLiteral("stream");
	id = QString::fromUtf8(obs_data_get_string(data, "id"));
	name = QString::fromUtf8(obs_data_get_string(data, "name"));
	autoStart = obs_data_get_bool(data, "auto_start");
	customEncoder = obs_data_get_bool(data, "custom_encoder");
	canvasUuid = QString::fromUtf8(obs_data_get_string(data, "canvas"));
	videoEncoder = QString::fromUtf8(obs_data_get_string(data, "video_encoder"));
	audioEncoder = QString::fromUtf8(obs_data_get_string(data, "audio_encoder"));
	audioTrack = (int)obs_data_get_int(data, "audio_track");
	audioTracks = obs_data_has_user_value(data, "audio_tracks") ? (int)obs_data_get_int(data, "audio_tracks") : 0;
	rescale = obs_data_get_bool(data, "rescale");
	width = (int)obs_data_get_int(data, "width");
	height = (int)obs_data_get_int(data, "height");

	obs_data_set_default_string(data, "record_format", "mkv");
	obs_data_set_default_string(data, "record_filename_format", "%CCYY-%MM-%DD %hh-%mm-%ss");
	recordPath = QString::fromUtf8(obs_data_get_string(data, "record_path"));
	recordFormat = QString::fromUtf8(obs_data_get_string(data, "record_format"));
	recordNoSpace = obs_data_get_bool(data, "record_no_space");
	recordFilenameFormat = QString::fromUtf8(obs_data_get_string(data, "record_filename_format"));
	recordMuxerSettings = QString::fromUtf8(obs_data_get_string(data, "record_muxer_settings"));

	obs_data_release(serviceSettings);
	obs_data_release(videoSettings);
	obs_data_release(audioSettings);

	if (obs_data_has_user_value(data, "service_type")) {
		serviceType = QString::fromUtf8(obs_data_get_string(data, "service_type"));
		serviceSettings = GetObjOrEmpty(data, "service_settings");
		videoSettings = GetObjOrEmpty(data, "video_settings");
		audioSettings = GetObjOrEmpty(data, "audio_settings");
	} else {
		/* Settings from version 1.0.0: URL + key, bitrates */
		serviceType = QStringLiteral("rtmp_custom");
		serviceSettings = obs_data_create();
		obs_data_set_string(serviceSettings, "server", obs_data_get_string(data, "url"));
		obs_data_set_string(serviceSettings, "key", obs_data_get_string(data, "key"));

		videoSettings = obs_data_create();
		obs_data_set_string(videoSettings, "rate_control", "CBR");
		obs_data_set_int(videoSettings, "bitrate",
				 obs_data_has_user_value(data, "video_bitrate")
					 ? obs_data_get_int(data, "video_bitrate")
					 : 6000);
		obs_data_set_int(videoSettings, "keyint_sec", 2);

		audioSettings = obs_data_create();
		obs_data_set_int(
			audioSettings, "bitrate",
			obs_data_has_user_value(data, "audio_bitrate") ? obs_data_get_int(data, "audio_bitrate") : 160);

		rescale = obs_data_get_int(data, "width") > 0 && obs_data_get_int(data, "height") > 0 &&
			  obs_data_has_user_value(data, "width");
	}

	if (serviceType != QStringLiteral("rtmp_common") && serviceType != QStringLiteral("rtmp_custom"))
		serviceType = QStringLiteral("rtmp_custom");
	if (audioTrack < 1 || audioTrack > MAX_AUDIO_MIXES)
		audioTrack = 1;
	audioTracks &= (1 << MAX_AUDIO_MIXES) - 1;
	audioSources.clear();
	obs_data_array_t *sources = obs_data_get_array(data, "audio_sources");
	for (size_t i = 0; i < obs_data_array_count(sources); i++) {
		obs_data_t *item = obs_data_array_item(sources, i);
		const QString uuid = QString::fromUtf8(obs_data_get_string(item, "uuid"));
		if (!uuid.isEmpty() && !audioSources.contains(uuid))
			audioSources.append(uuid);
		obs_data_release(item);
	}
	obs_data_array_release(sources);
	if (!audioTracks && audioSources.isEmpty())
		audioTracks = 1 << (audioTrack - 1);
	if (width <= 0 || height <= 0) {
		width = 1280;
		height = 720;
	}
}

void TargetConfig::Save(obs_data_t *data) const
{
	obs_data_set_string(data, "kind", kind.toUtf8().constData());
	obs_data_set_string(data, "id", id.toUtf8().constData());
	obs_data_set_string(data, "name", name.toUtf8().constData());
	obs_data_set_bool(data, "auto_start", autoStart);
	obs_data_set_string(data, "service_type", serviceType.toUtf8().constData());
	obs_data_set_obj(data, "service_settings", serviceSettings);
	obs_data_set_string(data, "canvas", canvasUuid.toUtf8().constData());
	obs_data_set_bool(data, "custom_encoder", customEncoder);
	obs_data_set_string(data, "video_encoder", videoEncoder.toUtf8().constData());
	obs_data_set_obj(data, "video_settings", videoSettings);
	obs_data_set_string(data, "audio_encoder", audioEncoder.toUtf8().constData());
	obs_data_set_obj(data, "audio_settings", audioSettings);
	obs_data_set_int(data, "audio_track", audioTrack);
	obs_data_set_int(data, "audio_tracks", audioTracks);
	obs_data_array_t *sources = obs_data_array_create();
	for (const QString &uuid : audioSources) {
		obs_data_t *item = obs_data_create();
		obs_data_set_string(item, "uuid", uuid.toUtf8().constData());
		obs_data_array_push_back(sources, item);
		obs_data_release(item);
	}
	obs_data_set_array(data, "audio_sources", sources);
	obs_data_array_release(sources);
	obs_data_set_bool(data, "rescale", rescale);
	obs_data_set_int(data, "width", width);
	obs_data_set_int(data, "height", height);
	obs_data_set_string(data, "record_path", recordPath.toUtf8().constData());
	obs_data_set_string(data, "record_format", recordFormat.toUtf8().constData());
	obs_data_set_bool(data, "record_no_space", recordNoSpace);
	obs_data_set_string(data, "record_filename_format", recordFilenameFormat.toUtf8().constData());
	obs_data_set_string(data, "record_muxer_settings", recordMuxerSettings.toUtf8().constData());
}

/* ------------------------------------------------------------------------- */

StreamTarget::StreamTarget(const TargetConfig &cfg, QObject *parent) : QObject(parent), config(cfg)
{
	connect(&waitTimer, &QTimer::timeout, this, &StreamTarget::CheckWaiting);
}

StreamTarget::~StreamTarget()
{
	if (output) {
		/* Disconnect first so that no callback refers to this object any more. */
		signal_handler_t *sh = obs_output_get_signal_handler(output);
		signal_handler_disconnect(sh, "start", OnOutputStart, this);
		signal_handler_disconnect(sh, "stop", OnOutputStop, this);
		signal_handler_disconnect(sh, "reconnect", OnOutputReconnect, this);
		signal_handler_disconnect(sh, "reconnect_success", OnOutputReconnectSuccess, this);
		if (obs_output_active(output) || obs_output_reconnecting(output))
			obs_output_force_stop(output);
	}
	ReleaseOutput();
}

bool StreamTarget::IsActive() const
{
	return output != nullptr || waitingSince != 0;
}

bool StreamTarget::SendsCanvas(const QString &canvasUuid) const
{
	return output && config.canvasUuid == canvasUuid && obs_output_active(output);
}

uint64_t StreamTarget::TotalBytes() const
{
	return output ? obs_output_get_total_bytes(output) : 0;
}

int StreamTarget::DroppedFrames() const
{
	return output ? obs_output_get_frames_dropped(output) : 0;
}

int StreamTarget::TotalFrames() const
{
	return output ? obs_output_get_total_frames(output) : 0;
}

void StreamTarget::SetState(TargetState newState, const QString &error)
{
	state = newState;
	lastError = error;
	emit StateChanged();
}

void StreamTarget::ReleaseOutput()
{
	LeaveSharedEncoders();

	obs_output_t *oldOutput = std::exchange(output, nullptr);
	obs_service_t *oldService = std::exchange(service, nullptr);
	QList<obs_encoder_t *> oldEncoders{std::exchange(videoEncoder, nullptr), std::exchange(audioEncoder, nullptr)};
	/* A tap may only close once its encoder is gone (no longer connected) */
	for (int i = 0; i < taps.size() && i < trackEncoders.size(); i++)
		RetireTap(taps[i], trackEncoders[i]);
	oldEncoders += trackEncoders;
	trackEncoders.clear();
	taps.clear();

	const auto release = [oldOutput, oldService, oldEncoders]() {
		obs_output_release(oldOutput);
		obs_service_release(oldService);
		for (obs_encoder_t *encoder : oldEncoders)
			obs_encoder_release(encoder);
	};
	if (!oldOutput) {
		/* Never started: nothing to wait for */
		release();
		return;
	}

	signal_handler_t *sh = obs_output_get_signal_handler(oldOutput);
	signal_handler_disconnect(sh, "start", OnOutputStart, this);
	signal_handler_disconnect(sh, "stop", OnOutputStop, this);
	signal_handler_disconnect(sh, "reconnect", OnOutputReconnect, this);
	signal_handler_disconnect(sh, "reconnect_success", OnOutputReconnectSuccess, this);

	auto *ending = new Ending();
	ending->name = config.name;
	if (!config.UsesObsEncoder())
		ending->encoderId = config.videoEncoder;
	ending->canvasUuid = config.canvasUuid;
	FreeInBackground(ending, release);
}

static bool FindOutputType(void *data, const char *id)
{
	auto *result = static_cast<const char **>(data);
	if ((obs_get_output_flags(id) & OBS_OUTPUT_SERVICE) != 0) {
		*result = id;
		return false;
	}
	return true;
}

static const char *OutputTypeForService(obs_service_t *service)
{
	const char *type = obs_service_get_preferred_output_type(service);
	if (type)
		return type;

	const char *protocol = obs_service_get_protocol(service);
	if (!protocol)
		return "rtmp_output";
	if (strcmp(protocol, "RTMP") == 0 || strcmp(protocol, "RTMPS") == 0)
		return "rtmp_output";
	if (strcmp(protocol, "SRT") == 0 || strcmp(protocol, "RIST") == 0)
		return "ffmpeg_mpegts_muxer";

	const char *found = nullptr;
	obs_enum_output_types_with_protocol(protocol, &found, FindOutputType);
	return found;
}

static bool CodecSupported(obs_service_t *service, const char *codec)
{
	const char **codecs = obs_service_get_supported_video_codecs(service);
	if (!codecs || !codec)
		return true;
	for (; *codecs; codecs++)
		if (strcmp(*codecs, codec) == 0)
			return true;
	return false;
}

bool StreamTarget::Start()
{
	if (IsActive())
		return true;
	if (config.UsesObsEncoder() || !EncoderStillEnding(config.videoEncoder))
		return StartNow();

	/* Waits without holding up OBS; Stop() ends it */
	obs_log(LOG_INFO, "Destination '%s' starts as soon as the last encoder has ended",
		config.name.toUtf8().constData());
	waitingSince = os_gettime_ns();
	waitTimer.start(100);
	SetState(TargetState::Starting);
	return true;
}

void StreamTarget::CheckWaiting()
{
	if (!EncoderStillEnding(config.videoEncoder)) {
		StopWaiting();
		StartNow();
	} else if (os_gettime_ns() - waitingSince > 60000000000ULL) {
		StopWaiting();
		SetState(TargetState::Error, T("Error.EncoderEnding"));
	}
}

void StreamTarget::StopWaiting()
{
	waitTimer.stop();
	waitingSince = 0;
}

bool StreamTarget::StartNow()
{
	const bool isRecord = config.IsRecord();
	const QByteArray baseName = QStringLiteral("dragoncast-%1").arg(config.id).toUtf8();

	/* A stream goes to a service (platform); a recording only needs encoders */
	const char *outputType = nullptr;
	if (!isRecord) {
		service = obs_service_create_private(config.serviceType.toUtf8().constData(), baseName.constData(),
						     config.serviceSettings);
		if (!service) {
			ReleaseOutput();
			SetState(TargetState::Error, T("Error.CreateOutput"));
			return false;
		}

		if (!obs_service_can_try_to_connect(service)) {
			ReleaseOutput();
			SetState(TargetState::Error, T("Error.MissingServerOrKey"));
			return false;
		}

		outputType = OutputTypeForService(service);
		if (!outputType) {
			ReleaseOutput();
			SetState(TargetState::Error, T("Error.Unsupported"));
			return false;
		}
	} else if (config.recordPath.trimmed().isEmpty()) {
		SetState(TargetState::Error, T("Error.RecordPath"));
		return false;
	}

	/* Video of the selected canvas (an extra canvas always needs its own encoder) */
	video_t *video = obs_get_video();
	if (!config.canvasUuid.isEmpty()) {
		obs_canvas_t *canvas = CanvasManager::Instance()->GetCanvas(config.canvasUuid);
		video = canvas && obs_canvas_has_video(canvas) ? obs_canvas_get_video(canvas) : nullptr;
		obs_canvas_release(canvas);
		if (!video) {
			ReleaseOutput();
			SetState(TargetState::Error, T("Error.CanvasMissing"));
			return false;
		}
	}

	if (config.UsesObsEncoder()) {
		obs_output_t *mainOutput = obs_frontend_get_streaming_output();
		if (mainOutput && obs_output_active(mainOutput)) {
			videoEncoder = obs_encoder_get_ref(obs_output_get_video_encoder(mainOutput));
			audioEncoder = obs_encoder_get_ref(obs_output_get_audio_encoder(mainOutput, 0));
		}
		obs_output_release(mainOutput);

		if (!videoEncoder || !audioEncoder) {
			ReleaseOutput();
			SetState(TargetState::Error, T("Error.MainStreamInactive"));
			return false;
		}
	} else {
		obs_data_t *videoSettings = obs_data_create();
		obs_data_apply(videoSettings, config.videoSettings);
		obs_data_t *audioSettings = obs_data_create();
		obs_data_apply(audioSettings, config.audioSettings);

		/* Same as OBS: let the service enforce its limits (max bitrate, keyframes, ...) */
		if (service)
			obs_service_apply_encoder_settings(service, videoSettings, audioSettings);

		/* Shared mode on an extra canvas: one encoder pair for all streams and
		 * recordings of this canvas whose (service-limited) settings are identical */
		QString poolKey;
		if (!config.customEncoder) {
			poolKey = QStringList{config.canvasUuid,
					      config.videoEncoder,
					      config.audioEncoder,
					      QString::number(config.audioTrack),
					      config.rescale
						      ? QStringLiteral("%1x%2").arg(config.width).arg(config.height)
						      : QStringLiteral("-"),
					      QString::fromUtf8(obs_data_get_json(videoSettings)),
					      QString::fromUtf8(obs_data_get_json(audioSettings))}
					  .join(QChar('|'));
			const SharedEncoders shared = SharedEncoderPool().value(poolKey);
			videoEncoder = obs_weak_encoder_get_encoder(shared.video);
			audioEncoder = obs_weak_encoder_get_encoder(shared.audio);
			if (videoEncoder && audioEncoder) {
				obs_log(LOG_INFO, "[%s] sharing an encoder on canvas %s", baseName.constData(),
					config.canvasUuid.toUtf8().constData());
			} else {
				obs_encoder_release(videoEncoder);
				obs_encoder_release(audioEncoder);
				videoEncoder = nullptr;
				audioEncoder = nullptr;
			}
		}

		if (!videoEncoder) {
			videoEncoder = obs_video_encoder_create(config.videoEncoder.toUtf8().constData(),
								(baseName + "-video").constData(), videoSettings,
								nullptr);
			audioEncoder = obs_audio_encoder_create(config.audioEncoder.toUtf8().constData(),
								(baseName + "-audio").constData(), audioSettings,
								(size_t)(config.audioTrack - 1), nullptr);

			if (videoEncoder && audioEncoder) {
				if (config.rescale && config.width > 0 && config.height > 0)
					obs_encoder_set_scaled_size(videoEncoder, (uint32_t)config.width,
								    (uint32_t)config.height);
				obs_encoder_set_video(videoEncoder, video);
				obs_encoder_set_audio(audioEncoder, obs_get_audio());

				if (!poolKey.isEmpty()) {
					SharedEncoders &shared = SharedEncoderPool()[poolKey];
					obs_weak_encoder_release(shared.video);
					obs_weak_encoder_release(shared.audio);
					shared.video = obs_encoder_get_weak_encoder(videoEncoder);
					shared.audio = obs_encoder_get_weak_encoder(audioEncoder);
				}
			}
		}
		obs_data_release(videoSettings);
		obs_data_release(audioSettings);

		if (!videoEncoder || !audioEncoder) {
			ReleaseOutput();
			SetState(TargetState::Error, T("Error.CreateEncoder"));
			return false;
		}
		if (!poolKey.isEmpty()) {
			SharedEncoderPool()[poolKey].users++;
			sharedKey = poolKey;
		}
	}

	if (service && !CodecSupported(service, obs_encoder_get_codec(videoEncoder))) {
		ReleaseOutput();
		SetState(TargetState::Error, T("Error.Unsupported"));
		return false;
	}

	/* A recording takes its own audio encoder for every track, also when the
	 * video encoder is shared (audio encoders cost next to nothing). The
	 * encoder name becomes the track title in the file. */
	if (isRecord) {
		obs_data_t *audioSettings = obs_data_create();
		obs_data_apply(audioSettings, config.audioSettings);
		const QByteArray audioId = config.audioEncoder.toUtf8();

		/* Mixer sources first, each on its own track named like in the mixer */
		for (const QString &uuid : config.audioSources) {
			if (trackEncoders.size() >= MAX_OUTPUT_AUDIO_ENCODERS)
				break;
			obs_source_t *source = obs_get_source_by_uuid(uuid.toUtf8().constData());
			if (!source) {
				obs_log(LOG_WARNING, "Recording '%s': audio source %s no longer exists",
					config.name.toUtf8().constData(), uuid.toUtf8().constData());
				continue;
			}
			const QByteArray name = obs_source_get_name(source);
			const QByteArray tapName = baseName + "-tap" + QByteArray::number(taps.size() + 1);
			SourceAudioTap *tap = SourceAudioTap::Create(source, tapName.constData());
			obs_source_release(source);
			obs_encoder_t *encoder = tap ? obs_audio_encoder_create(audioId.constData(), name.constData(),
										audioSettings, 0, nullptr)
						     : nullptr;
			if (!encoder) {
				delete tap;
				break;
			}
			obs_encoder_set_audio(encoder, tap->Audio());
			taps.append(tap);
			trackEncoders.append(encoder);
		}

		/* Then the OBS mixer tracks, named like in OBS' output settings */
		config_t *profile = obs_frontend_get_profile_config();
		for (int track = 0; track < MAX_AUDIO_MIXES; track++) {
			if (!(config.audioTracks & (1 << track)) || trackEncoders.size() >= MAX_OUTPUT_AUDIO_ENCODERS)
				continue;
			const QByteArray key = "Track" + QByteArray::number(track + 1) + "Name";
			const char *trackName = profile ? config_get_string(profile, "AdvOut", key.constData())
							: nullptr;
			const QByteArray name = trackName && *trackName ? QByteArray(trackName)
									: T("Track.Default").arg(track + 1).toUtf8();
			obs_encoder_t *encoder = obs_audio_encoder_create(audioId.constData(), name.constData(),
									  audioSettings, (size_t)track, nullptr);
			if (!encoder)
				break;
			obs_encoder_set_audio(encoder, obs_get_audio());
			trackEncoders.append(encoder);
		}
		obs_data_release(audioSettings);

		if (trackEncoders.isEmpty()) {
			ReleaseOutput();
			SetState(TargetState::Error, T("Error.CreateEncoder"));
			return false;
		}
	}

	output = isRecord ? CreateRecorder(baseName)
			  : obs_output_create(outputType, baseName.constData(), nullptr, nullptr);
	if (!output) {
		ReleaseOutput();
		SetState(TargetState::Error, T(isRecord ? "Error.RecordFailed" : "Error.CreateOutput"));
		return false;
	}

	signal_handler_t *sh = obs_output_get_signal_handler(output);
	signal_handler_connect(sh, "start", OnOutputStart, this);
	signal_handler_connect(sh, "stop", OnOutputStop, this);
	signal_handler_connect(sh, "reconnect", OnOutputReconnect, this);
	signal_handler_connect(sh, "reconnect_success", OnOutputReconnectSuccess, this);

	if (service) {
		obs_output_set_service(output, service);
		obs_output_set_reconnect_settings(output, 20, 10);
	}
	obs_output_set_video_encoder(output, videoEncoder);
	if (isRecord) {
		for (int i = 0; i < trackEncoders.size(); i++)
			obs_output_set_audio_encoder(output, trackEncoders[i], (size_t)i);
	} else {
		obs_output_set_audio_encoder(output, audioEncoder, 0);
	}

	SetState(TargetState::Starting);
	obs_log(LOG_INFO, "Starting %s '%s' (%s)", isRecord ? "recording" : "stream", config.name.toUtf8().constData(),
		obs_output_get_id(output));

	if (!obs_output_start(output)) {
		const char *err = obs_output_get_last_error(output);
		QString msg = T(isRecord ? "Error.RecordFailed" : "Error.StartFailed");
		if (err && *err)
			msg += QStringLiteral(": ") + QString::fromUtf8(err);
		obs_log(LOG_WARNING, "'%s' failed to start: %s", config.name.toUtf8().constData(), err ? err : "");
		ReleaseOutput();
		SetState(TargetState::Error, msg);
		return false;
	}
	return true;
}

static QString RecordingExtension(const QString &format)
{
	if (format == QStringLiteral("mpegts"))
		return QStringLiteral("ts");
	if (format == QStringLiteral("hybrid_mp4") || format == QStringLiteral("fragmented_mp4"))
		return QStringLiteral("mp4");
	if (format == QStringLiteral("hybrid_mov") || format == QStringLiteral("fragmented_mov"))
		return QStringLiteral("mov");
	return format.isEmpty() ? QStringLiteral("mkv") : format;
}

/* The recording output: same file names and formats as OBS' own recording */
obs_output_t *StreamTarget::CreateRecorder(const QByteArray &baseName)
{
	const QString format = config.recordFormat;
	const bool hybrid = format.startsWith(QStringLiteral("hybrid_"));
	const bool fragmented = format.startsWith(QStringLiteral("fragmented_"));

	/* File name: OBS' formatting codes plus the recording's name, so that
	 * several recordings running at the same time do not collide. */
	QString safeName = config.name;
	safeName.remove(QRegularExpression(QStringLiteral("[%/\\\\:*?\"<>|]")));
	QString pattern = config.recordFilenameFormat.isEmpty() ? QStringLiteral("%CCYY-%MM-%DD %hh-%mm-%ss")
								: config.recordFilenameFormat;
	if (!safeName.trimmed().isEmpty())
		pattern += QStringLiteral(" ") + safeName.trimmed();
	if (config.recordNoSpace)
		pattern.replace(QLatin1Char(' '), QLatin1Char('_'));

	char *file = os_generate_formatted_filename(RecordingExtension(format).toUtf8().constData(),
						    !config.recordNoSpace, pattern.toUtf8().constData());
	QString dir = config.recordPath.trimmed();
	while (dir.endsWith(QLatin1Char('/')) || dir.endsWith(QLatin1Char('\\')))
		dir.chop(1);
	os_mkdirs(dir.toUtf8().constData());
	const QString path = dir + QStringLiteral("/") + QString::fromUtf8(file);
	bfree(file);

	QString muxer = config.recordMuxerSettings.trimmed();
	if (fragmented && !muxer.contains(QStringLiteral("movflags")))
		muxer = (QStringLiteral("movflags=frag_keyframe+empty_moov+delay_moov ") + muxer).trimmed();

	obs_data_t *settings = obs_data_create();
	obs_data_set_string(settings, "path", path.toUtf8().constData());
	obs_data_set_string(settings, "muxer_settings", muxer.toUtf8().constData());
	obs_output_t *recorder =
		obs_output_create(hybrid ? "mp4_output" : "ffmpeg_muxer", baseName.constData(), settings, nullptr);
	obs_data_release(settings);

	if (recorder)
		obs_log(LOG_INFO, "Recording '%s' writes to '%s'", config.name.toUtf8().constData(),
			path.toUtf8().constData());
	return recorder;
}

void StreamTarget::Stop(bool force)
{
	if (waitingSince) {
		StopWaiting();
		SetState(TargetState::Stopped);
		return;
	}
	if (!output)
		return;
	/* Only force what is still running: an output that is stopped again when it
	 * has just ended never reports its end, and freeing it would wait forever */
	const bool running = obs_output_active(output);
	if (state == TargetState::Stopping && stopSent && (!force || stopForced || !running))
		return;
	/* OBS ignores a normal stop while it still connects: OnOutputStart repeats it */
	stopSent = force || running;
	stopForced = force;

	LeaveSharedEncoders();
	SetState(TargetState::Stopping);
	if (force)
		obs_output_force_stop(output);
	else
		obs_output_stop(output);
}

void StreamTarget::HandleStopped(int code, const QString &outputError)
{
	ReleaseOutput();

	if (code == OBS_OUTPUT_SUCCESS) {
		obs_log(LOG_INFO, "Destination '%s' stopped", config.name.toUtf8().constData());
		SetState(TargetState::Stopped);
		return;
	}

	const char *key;
	switch (code) {
	case OBS_OUTPUT_BAD_PATH:
	case OBS_OUTPUT_INVALID_STREAM:
		key = "Error.InvalidStream";
		break;
	case OBS_OUTPUT_CONNECT_FAILED:
		key = "Error.ConnectFailed";
		break;
	case OBS_OUTPUT_DISCONNECTED:
		key = "Error.Disconnected";
		break;
	case OBS_OUTPUT_UNSUPPORTED:
		key = "Error.Unsupported";
		break;
	case OBS_OUTPUT_ENCODE_ERROR:
		key = "Error.Encode";
		break;
	default:
		key = "Error.Generic";
		break;
	}

	QString msg = T(key);
	if (!outputError.isEmpty())
		msg += QStringLiteral(" (") + outputError + QStringLiteral(")");

	obs_log(LOG_WARNING, "Destination '%s' stopped with code %d: %s", config.name.toUtf8().constData(), code,
		outputError.toUtf8().constData());
	SetState(TargetState::Error, msg);
}

/* Output signals arrive on libobs threads; forward them to the UI thread. */

void StreamTarget::OnOutputStart(void *data, calldata_t *)
{
	auto *self = static_cast<StreamTarget *>(data);
	QMetaObject::invokeMethod(
		self,
		[self]() {
			if (self->state != TargetState::Stopping)
				self->SetState(TargetState::Live);
			else if (!self->stopSent)
				self->Stop();
		},
		Qt::QueuedConnection);
}

void StreamTarget::OnOutputStop(void *data, calldata_t *cd)
{
	auto *self = static_cast<StreamTarget *>(data);
	obs_output_t *out = static_cast<obs_output_t *>(calldata_ptr(cd, "output"));
	const int code = (int)calldata_int(cd, "code");
	const char *err = out ? obs_output_get_last_error(out) : nullptr;
	const QString errText = err ? QString::fromUtf8(err) : QString();

	QMetaObject::invokeMethod(
		self,
		[self, out, code, errText]() {
			if (self->output && self->output == out)
				self->HandleStopped(code, errText);
		},
		Qt::QueuedConnection);
}

void StreamTarget::OnOutputReconnect(void *data, calldata_t *)
{
	auto *self = static_cast<StreamTarget *>(data);
	QMetaObject::invokeMethod(self, [self]() { self->SetState(TargetState::Reconnecting); }, Qt::QueuedConnection);
}

void StreamTarget::OnOutputReconnectSuccess(void *data, calldata_t *)
{
	auto *self = static_cast<StreamTarget *>(data);
	QMetaObject::invokeMethod(self, [self]() { self->SetState(TargetState::Live); }, Qt::QueuedConnection);
}
