/*
DragonCast - multistreaming plugin for OBS Studio
Copyright (C) 2026 RedDragonNode

This program is free software; you can redistribute it and/or modify
it under the terms of the GNU General Public License as published by
the Free Software Foundation; either version 2 of the License, or
(at your option) any later version.
*/

#include "obs-stream.hpp"
#include "stream-target.hpp"

#include <obs.h>
#include <obs-frontend-api.h>
#include <obs-module.h>
#include <util/config-file.h>

#include <QAction>
#include <QApplication>
#include <QListWidget>
#include <QPushButton>
#include <QStackedWidget>
#include <QTimer>
#include <QWidget>

#include <cstring>
#include <mutex>
#include <utility>

static QString T(const char *key)
{
	return QString::fromUtf8(obs_module_text(key));
}

static bool obsReady = false;

void SetObsStreamReady(bool ready)
{
	obsReady = ready;
}

bool ObsStreamReady()
{
	return obsReady;
}

ObsStreamInfo ReadObsStream()
{
	ObsStreamInfo info;
	config_t *cfg = obs_frontend_get_profile_config();
	if (!cfg)
		return info;
	/* [Auth] Type is the service; the name is kept in the service's section */
	const char *type = config_get_string(cfg, "Auth", "Type");
	if (!type || !*type)
		return info;
	info.signedIn = true;
	info.service = QString::fromUtf8(type);
	const char *name = config_get_string(cfg, type, "Name");
	if ((!name || !*name) && info.service.startsWith(QLatin1String("YouTube")))
		name = config_get_string(cfg, "YouTube", "ChannelName");
	info.account = QString::fromUtf8(name ? name : "");

	info.enhanced = config_get_bool(cfg, "Stream1", "EnableMultitrackVideo");
	const char *canvasUuid = config_get_string(cfg, "Stream1", "MultitrackExtraCanvas");
	if (info.enhanced && canvasUuid && *canvasUuid) {
		if (obs_canvas_t *canvas = obs_get_canvas_by_uuid(canvasUuid)) {
			info.extraCanvas = QString::fromUtf8(obs_canvas_get_name(canvas));
			obs_canvas_release(canvas);
		}
	}
	return info;
}

QStringList ObsStreamLines(const ObsStreamInfo &info, bool withAccount)
{
	/* The service is in the title already */
	QStringList lines;
	if (withAccount && !info.account.isEmpty())
		lines << T("ObsStream.Account").arg(info.account);
	if (info.enhanced) {
		lines << T("ObsStream.Enhanced");
		if (!info.extraCanvas.isEmpty())
			lines << T("ObsStream.ExtraCanvas").arg(info.extraCanvas);
	}
	return lines;
}

bool ObsStreamActive()
{
	if (!obsReady)
		return false;
	obs_output_t *output = obs_frontend_get_streaming_output();
	const bool active = obs_frontend_streaming_active() || (output && obs_output_active(output));
	obs_output_release(output);
	return active;
}

/* While OBS prepares the stream and connects, the output is not active yet and
 * there is no event for it; OBS blocks its own stream button for that time */
static bool ObsStreamStarting()
{
	auto *main = static_cast<QWidget *>(obs_frontend_get_main_window());
	auto *button = main ? main->findChild<QPushButton *>(QStringLiteral("streamButton")) : nullptr;
	return button && !button->isEnabled();
}

void WhenObsStreamSettled(QObject *context, const std::function<void(bool up)> &then)
{
	if (obsReady && ObsStreamStarting())
		QTimer::singleShot(100, context, [context, then]() { WhenObsStreamSettled(context, then); });
	else
		then(ObsStreamActive());
}

static bool stopPending = false;

bool ObsStreamStopPending()
{
	return stopPending;
}

void StartObsStream()
{
	stopPending = false;
	if (obsReady && !ObsStreamActive() && !ObsStreamStarting())
		obs_frontend_streaming_start();
}

void StopObsStream()
{
	if (!obsReady || stopPending)
		return;
	stopPending = true;
	WhenObsStreamSettled(qApp, [](bool up) {
		if (stopPending && up)
			obs_frontend_streaming_stop();
		stopPending = false;
	});
}

static std::mutex keptMutex;
static obs_output_t *keptOutput = nullptr;
static obs_weak_output_t *watchedOutput = nullptr;

static void FreeKeptOutput()
{
	obs_output_t *output;
	{
		const std::lock_guard<std::mutex> lock(keptMutex);
		output = std::exchange(keptOutput, nullptr);
	}
	if (output)
		StreamTarget::EndObsStream(output);
}

static void KeepOutput(void *, calldata_t *data)
{
	const std::lock_guard<std::mutex> lock(keptMutex);
	if (!keptOutput)
		keptOutput = obs_output_get_ref(static_cast<obs_output_t *>(calldata_ptr(data, "output")));
}

/* OBS has connected to this signal before us: its own release is already in the
 * queue of the UI thread, ours comes after it and is the last one */
static void OutputStopped(void *, calldata_t *data)
{
	KeepOutput(nullptr, data);
	QMetaObject::invokeMethod(qApp, FreeKeptOutput, Qt::QueuedConnection);
}

static void UnwatchOutput()
{
	obs_output_t *output = obs_weak_output_get_output(watchedOutput);
	if (output) {
		signal_handler_t *sh = obs_output_get_signal_handler(output);
		signal_handler_disconnect(sh, "stopping", KeepOutput, nullptr);
		signal_handler_disconnect(sh, "stop", OutputStopped, nullptr);
		obs_output_release(output);
	}
	obs_weak_output_release(std::exchange(watchedOutput, nullptr));
}

void WatchObsOutput()
{
	obs_output_t *output = obs_frontend_get_streaming_output();
	/* Any other output of OBS lives on after the stream: nothing to free */
	if (output && strcmp(obs_output_get_name(output), "rtmp multitrack video") == 0 &&
	    !obs_weak_output_references_output(watchedOutput, output)) {
		UnwatchOutput();
		watchedOutput = obs_output_get_weak_output(output);
		signal_handler_t *sh = obs_output_get_signal_handler(output);
		signal_handler_connect(sh, "stopping", KeepOutput, nullptr);
		signal_handler_connect(sh, "stop", OutputStopped, nullptr);
	}
	obs_output_release(output);
}

void ForgetObsOutput()
{
	UnwatchOutput();
	FreeKeptOutput();
}

void OpenObsStreamSettings()
{
	auto *main = static_cast<QWidget *>(obs_frontend_get_main_window());
	QAction *action = main ? main->findChild<QAction *>(QStringLiteral("action_Settings")) : nullptr;
	if (!action)
		return;
	/* The dialog runs modal: switch the page once it is up */
	QTimer::singleShot(0, []() {
		for (QWidget *w : QApplication::topLevelWidgets()) {
			if (QString::fromLatin1(w->metaObject()->className()) != QLatin1String("OBSBasicSettings"))
				continue;
			auto *list = w->findChild<QListWidget *>(QStringLiteral("listWidget"));
			auto *pages = w->findChild<QStackedWidget *>(QStringLiteral("settingsPages"));
			QWidget *stream = w->findChild<QWidget *>(QStringLiteral("streamPage"));
			if (list && pages && stream && pages->indexOf(stream) >= 0)
				list->setCurrentRow(pages->indexOf(stream));
		}
	});
	action->trigger();
}
