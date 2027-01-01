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

#include <QObject>
#include <QList>
#include <QString>
#include <QStringList>
#include <QTimer>

#include <cstdint>

/* Kick's ingest server: the same for every channel, only the key differs */
inline constexpr const char *KickServer = "rtmps://fa723fc1b171.global-contribute.live-video.net/";
/* A custom server that is Kick: marked by the dialog, or Kick's server typed in */
bool IsKickTarget(obs_data_t *serviceSettings);

struct TargetConfig {
	TargetConfig();
	TargetConfig(const TargetConfig &other);
	TargetConfig &operator=(const TargetConfig &other);
	~TargetConfig();

	/* "stream" (a platform) or "record" (a file); both have encoder and audio */
	QString kind = QStringLiteral("stream");
	QString id;
	QString name;
	/* Stream: starts and stops with the OBS stream; recording: with the OBS recording */
	bool autoStart = false;

	/* Destination, same as OBS Settings -> Stream */
	QString serviceType = QStringLiteral("rtmp_common"); /* rtmp_common or rtmp_custom */
	obs_data_t *serviceSettings = nullptr;               /* service, server, key, ... */

	/* Output, same as OBS Settings -> Output (Advanced) */
	QString canvasUuid; /* empty = main canvas */
	bool customEncoder = false;
	QString videoEncoder = QStringLiteral("obs_x264");
	obs_data_t *videoSettings = nullptr;
	QString audioEncoder = QStringLiteral("ffmpeg_aac");
	obs_data_t *audioSettings = nullptr;
	int audioTrack = 1; /* 1-based mixer index (stream) */
	/* Recording: mixer tracks to record, bit 0 = track 1 (like OBS' recording) */
	int audioTracks = 1;
	/* Recording: audio sources from the mixer, each on its own track named after
	 * the source (UUIDs; recorded before the OBS tracks) */
	QStringList audioSources;
	bool rescale = false;
	int width = 1280;
	int height = 720;

	/* Recording, same as OBS Settings -> Output (Advanced) -> Recording */
	QString recordPath;
	QString recordFormat = QStringLiteral("mkv");
	bool recordNoSpace = false;
	QString recordFilenameFormat = QStringLiteral("%CCYY-%MM-%DD %hh-%mm-%ss");
	QString recordMuxerSettings;

	bool IsRecord() const { return kind == QStringLiteral("record"); }
	/* Shares the encoder of OBS' own stream, which has to be running */
	bool UsesObsEncoder() const { return !customEncoder && canvasUuid.isEmpty(); }
	QString ServerUrl() const;
	QString ServiceName() const;
	/* Display name of the recording format, as in OBS */
	QString FormatName() const;

	void Load(obs_data_t *data);
	void Save(obs_data_t *data) const;
};

enum class TargetState { Stopped, Starting, Live, Reconnecting, Stopping, Error };

class StreamTarget : public QObject {
	Q_OBJECT

public:
	/* Stopped targets are freed in the background; OBS may only close after that */
	static void FinishEndings(int maxSeconds);
	static bool EndingsAbandoned();
	/* Takes over a reference to the output of OBS' own stream */
	static void EndObsStream(obs_output_t *obsOutput);
	/* OBS can only change its video once no ending encoder uses it any more */
	static void WaitForMainVideo(int maxSeconds);
	static bool EndingOnCanvas(const QString &canvasUuid);

	explicit StreamTarget(const TargetConfig &config, QObject *parent = nullptr);
	~StreamTarget() override;

	const TargetConfig &Config() const { return config; }
	void SetConfig(const TargetConfig &newConfig) { config = newConfig; }

	/* Returns false and sets errorText (localized) when the start could not be initiated. */
	bool Start();
	void Stop(bool force = false);

	bool IsActive() const;
	bool SendsCanvas(const QString &canvasUuid) const;
	TargetState State() const { return state; }
	QString LastError() const { return lastError; }
	uint64_t TotalBytes() const;
	/* Not sent because the connection was too slow, and all frames */
	int DroppedFrames() const;
	int TotalFrames() const;

signals:
	void StateChanged();

private:
	static void OnOutputStart(void *data, calldata_t *cd);
	static void OnOutputStop(void *data, calldata_t *cd);
	static void OnOutputReconnect(void *data, calldata_t *cd);
	static void OnOutputReconnectSuccess(void *data, calldata_t *cd);

	void SetState(TargetState newState, const QString &error = QString());
	void HandleStopped(int code, const QString &outputError);
	void ReleaseOutput();
	void LeaveSharedEncoders();
	bool StartNow();
	void CheckWaiting();
	void StopWaiting();
	obs_output_t *CreateRecorder(const QByteArray &baseName);

	TargetConfig config;
	TargetState state = TargetState::Stopped;
	QString lastError;
	bool stopSent = false;
	bool stopForced = false;
	/* Start() waits for an encoder that is still ending */
	uint64_t waitingSince = 0;
	QTimer waitTimer;
	/* Entry in the pool of shared canvas encoders, empty if none */
	QString sharedKey;

	obs_output_t *output = nullptr;
	obs_service_t *service = nullptr;
	obs_encoder_t *videoEncoder = nullptr;
	obs_encoder_t *audioEncoder = nullptr;
	/* Recording: one audio encoder per recorded track */
	QList<obs_encoder_t *> trackEncoders;
	/* Taps for the source tracks (same order as the first trackEncoders) */
	QList<class SourceAudioTap *> taps;
};
