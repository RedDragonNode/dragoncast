/*
DragonCast - multistreaming plugin for OBS Studio
Copyright (C) 2026 RedDragonNode

This program is free software; you can redistribute it and/or modify
it under the terms of the GNU General Public License as published by
the Free Software Foundation; either version 2 of the License, or
(at your option) any later version.

This program is distributed in the hope that it will be useful,
but WITHOUT ANY WARRANTY; without even the implied warranty of
MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
GNU General Public License for more details.

You should have received a copy of the GNU General Public License along
with this program. If not, see <https://www.gnu.org/licenses/>
*/

#include "multistream-dock.hpp"
#include "canvas-dock.hpp"
#include "canvas-manager.hpp"
#include "dragondock-client.hpp"
#include "accounts.hpp"
#include "chat-hub.hpp"
#include "chat-docks.hpp"
#include "streamerbot.hpp"
#include "canvas-projector.hpp"
#include "obs-stream.hpp"
#include "chat-source.hpp"
#include <QHash>
#include "net-http.hpp"

#include <obs-module.h>
#include <obs-frontend-api.h>
#include <plugin-support.h>

#include <cstring>

#include <QAction>
#include <QTimer>
#include <QDir>
#include <QFile>
#include <QDockWidget>
#include <QMainWindow>
#include <QMap>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSet>
#include <QPointer>
#include <QThread>

#define NOMINMAX
#include <windows.h>

OBS_DECLARE_MODULE()
OBS_MODULE_USE_DEFAULT_LOCALE(PLUGIN_NAME, "en-US")

static QPointer<MultistreamDock> dock;
static QPointer<PopoutChat> multiChatDock;
static QPointer<ActivityDock> activityDock;
/* The user's own SleepyChat feeds with "as dock", by feed id */
static QHash<QString, QPointer<PopoutChat>> feedDocks;

static QByteArray FeedDockId(const QString &feedId)
{
	return QStringLiteral("dragoncast-feed-%1").arg(feedId).toUtf8();
}

static QString FeedDockTitle(const FeedEntry &f)
{
	return QStringLiteral("DragonCast %1").arg(f.name.isEmpty() ? f.id : f.name);
}

/* Adds, renames and removes the feed docks to match the settings */
static void SyncFeedDocks()
{
	auto *mainWindow = static_cast<QMainWindow *>(obs_frontend_get_main_window());
	QSet<QString> wanted;
	/* Streamer.bot connected: SleepyChat rests, its feed docks go */
	const bool sb = StreamerBot::Instance()->Active();
	for (const FeedEntry &f : AccountManager::Instance()->Feeds()) {
		if (sb || f.id == FeedCombined || f.id == FeedActivity || !f.dock)
			continue;
		wanted.insert(f.id);
		QPointer<PopoutChat> existing = feedDocks.value(f.id);
		if (existing) {
			/* OBS' Docks menu follows the dock's title */
			if (auto *d = qobject_cast<QDockWidget *>(existing->parentWidget()))
				d->setWindowTitle(FeedDockTitle(f));
			continue;
		}
		auto *w = new PopoutChat(
			f.id,
			[]() {
				if (dock)
					dock->OpenSettings(6);
			},
			mainWindow);
		if (obs_frontend_add_dock_by_id(FeedDockId(f.id).constData(), FeedDockTitle(f).toUtf8().constData(),
						w)) {
			feedDocks.insert(f.id, w);
			DragonDockRegisterDock(QString::fromUtf8(FeedDockId(f.id)));
		} else {
			delete w;
		}
	}
	for (const QString &id : feedDocks.keys()) {
		if (wanted.contains(id))
			continue;
		QPointer<PopoutChat> w = feedDocks.take(id);
		if (w)
			w->CloseBrowser();
		/* OBS deletes the dock and the widget */
		obs_frontend_remove_dock(FeedDockId(id).constData());
		DragonDockUnregisterDock(QString::fromUtf8(FeedDockId(id)));
	}
}

static QMap<QString, QPointer<CanvasDock>> canvasDocks;

static QByteArray CanvasDockId(const QString &uuid)
{
	return QStringLiteral("dragoncast-canvas-%1").arg(uuid).toUtf8();
}

static void RemoveCanvasDock(const QString &uuid)
{
	if (!canvasDocks.contains(uuid))
		return;
	canvasDocks.remove(uuid);
	obs_frontend_remove_dock(CanvasDockId(uuid).constData());
	DragonDockUnregisterDock(QString::fromUtf8(CanvasDockId(uuid)));
}

/* One dock per canvas of this plugin, created and removed with the canvases */
/* Set once OBS has finished loading: from then on canvas docks that come back
 * with a scene collection get their old place (at startup OBS does that) */
static bool startupDone = false;

static QString CaptureDockState(QDockWidget *dockWidget)
{
	auto *mainWindow = static_cast<QMainWindow *>(obs_frontend_get_main_window());
	QJsonObject o;
	o[QStringLiteral("visible")] = dockWidget->toggleViewAction()->isChecked();
	o[QStringLiteral("floating")] = dockWidget->isFloating();
	const QRect g = dockWidget->geometry();
	o[QStringLiteral("x")] = g.x();
	o[QStringLiteral("y")] = g.y();
	o[QStringLiteral("w")] = g.width();
	o[QStringLiteral("h")] = g.height();
	o[QStringLiteral("area")] = (int)mainWindow->dockWidgetArea(dockWidget);
	for (QDockWidget *other : mainWindow->tabifiedDockWidgets(dockWidget))
		if (!other->objectName().isEmpty()) {
			o[QStringLiteral("tab")] = other->objectName();
			break;
		}
	return QString::fromUtf8(QJsonDocument(o).toJson(QJsonDocument::Compact));
}

static void RestoreDockState(QDockWidget *dockWidget, const QString &json)
{
	const QJsonObject o = QJsonDocument::fromJson(json.toUtf8()).object();
	if (o.isEmpty() || !o.value(QStringLiteral("visible")).toBool())
		return;
	auto *mainWindow = static_cast<QMainWindow *>(obs_frontend_get_main_window());
	const QRect g(o.value(QStringLiteral("x")).toInt(), o.value(QStringLiteral("y")).toInt(),
		      o.value(QStringLiteral("w")).toInt(), o.value(QStringLiteral("h")).toInt());
	if (o.value(QStringLiteral("floating")).toBool()) {
		dockWidget->setFloating(true);
		dockWidget->show();
		if (g.width() > 50 && g.height() > 50)
			dockWidget->setGeometry(g);
		return;
	}
	auto area = (Qt::DockWidgetArea)o.value(QStringLiteral("area")).toInt();
	if (area == Qt::NoDockWidgetArea)
		area = Qt::RightDockWidgetArea;
	mainWindow->addDockWidget(area, dockWidget);
	const QString tab = o.value(QStringLiteral("tab")).toString();
	if (QDockWidget *other = tab.isEmpty() ? nullptr : mainWindow->findChild<QDockWidget *>(tab))
		if (!other->isFloating() && other != dockWidget)
			mainWindow->tabifyDockWidget(other, dockWidget);
	dockWidget->show();
	if (g.width() > 50)
		mainWindow->resizeDocks({dockWidget}, {g.width()}, Qt::Horizontal);
}

static void SyncCanvasDocks()
{
	const QList<CanvasInfo> canvases = CanvasManager::Instance()->Canvases();

	for (const QString &uuid : canvasDocks.keys()) {
		bool exists = false;
		for (const CanvasInfo &info : canvases)
			exists = exists || info.uuid == uuid;
		if (!exists || !canvasDocks[uuid])
			RemoveCanvasDock(uuid);
	}

	auto *mainWindow = static_cast<QMainWindow *>(obs_frontend_get_main_window());
	for (const CanvasInfo &info : canvases) {
		const QString name = CanvasManager::Instance()->CanvasName(info.uuid);
		const QString title = QString::fromUtf8(obs_module_text("Canvas.DockTitle")).arg(name);

		if (canvasDocks.contains(info.uuid)) {
			if (QWidget *dockWidget = canvasDocks[info.uuid]->parentWidget())
				dockWidget->setWindowTitle(title);
			continue;
		}

		obs_canvas_t *canvas = CanvasManager::Instance()->GetCanvas(info.uuid);
		if (!canvas)
			continue;
		auto *canvasDock = new CanvasDock(canvas, mainWindow);
		obs_canvas_release(canvas);

		if (obs_frontend_add_dock_by_id(CanvasDockId(info.uuid).constData(), title.toUtf8().constData(),
						canvasDock)) {
			canvasDocks.insert(info.uuid, canvasDock);
			DragonDockRegisterDock(QString::fromUtf8(CanvasDockId(info.uuid)));
			/* Back in a scene collection: put the dock where it was */
			if (startupDone && !info.dockState.isEmpty()) {
				QPointer<CanvasDock> guard(canvasDock);
				const QString state = info.dockState;
				QTimer::singleShot(0, canvasDock, [guard, state]() {
					if (guard)
						if (auto *dockWidget =
							    qobject_cast<QDockWidget *>(guard->parentWidget()))
							RestoreDockState(dockWidget, state);
				});
			}
		} else {
			delete canvasDock;
		}
	}
}

static void ShowCanvasDock(const QString &uuid, bool created)
{
	if (!canvasDocks.contains(uuid) || !canvasDocks[uuid])
		return;
	auto *dockWidget = qobject_cast<QDockWidget *>(canvasDocks[uuid]->parentWidget());
	if (!dockWidget)
		return;
	if (created) {
		dockWidget->setFloating(true);
		dockWidget->resize(420, 760);
	}
	dockWidget->setVisible(true);
	dockWidget->raise();
	dockWidget->activateWindow();
}

static void RemoveAllCanvasDocks()
{
	for (const QString &uuid : canvasDocks.keys())
		RemoveCanvasDock(uuid);
}

/* The scenes dock's folders and the favourites moved to DragonDock. What an
 * older DragonCast saved stays in the collection, so nothing is lost when
 * DragonDock is not installed (DragonDock reads it once from here). */
static QString legacySceneTree;
static obs_data_array_t *legacyFavorites = nullptr;

static void ClearLegacy()
{
	legacySceneTree.clear();
	obs_data_array_release(legacyFavorites);
	legacyFavorites = nullptr;
}

static void save_callback(obs_data_t *save_data, bool saving, void *)
{
	if (saving) {
		obs_data_t *obj = obs_data_create();
		/* Remember where the canvas docks are, for coming back to this collection */
		for (auto it = canvasDocks.cbegin(); it != canvasDocks.cend(); ++it)
			if (it.value())
				if (auto *dockWidget = qobject_cast<QDockWidget *>(it.value()->parentWidget()))
					CanvasManager::Instance()->SetDockState(it.key(), CaptureDockState(dockWidget));
		CanvasManager::Instance()->Save(obj);
		if (!legacySceneTree.isEmpty())
			obs_data_set_string(obj, "main_scene_tree", legacySceneTree.toUtf8().constData());
		if (legacyFavorites)
			obs_data_set_array(obj, "favorites", legacyFavorites);
		obs_data_set_obj(save_data, "dragoncast", obj);
		obs_data_release(obj);
	} else {
		obs_data_t *obj = obs_data_get_obj(save_data, "dragoncast");
		/* Scene collections saved before the rename to DragonCast */
		if (!obj)
			obj = obs_data_get_obj(save_data, "obs-multistream");
		CanvasManager::Instance()->Load(obj);
		ClearLegacy();
		legacySceneTree = QString::fromUtf8(obs_data_get_string(obj, "main_scene_tree"));
		legacyFavorites = obs_data_get_array(obj, "favorites");
		obs_data_release(obj);
	}
}

MODULE_EXPORT const char *obs_module_name(void)
{
	return obs_module_text("PluginName");
}

MODULE_EXPORT const char *obs_module_description(void)
{
	return obs_module_text("Description");
}

/* The transition of the main canvas starts */
static void main_transition_started(void *, calldata_t *)
{
	CanvasManager *manager = CanvasManager::Instance();
	QMetaObject::invokeMethod(manager, &CanvasManager::FollowMainTransition, Qt::QueuedConnection);
}

static void WatchMainTransition(obs_source_t *source, bool watch)
{
	if (!source || obs_source_get_type(source) != OBS_SOURCE_TYPE_TRANSITION)
		return;
	signal_handler_t *sh = obs_source_get_signal_handler(source);
	if (watch)
		signal_handler_connect(sh, "transition_start", main_transition_started, nullptr);
	else
		signal_handler_disconnect(sh, "transition_start", main_transition_started, nullptr);
}

/* OBS's transitions are private sources, so there is no global signal for them.
 * The one in use sits in channel 0 of the main canvas; OBS puts it there before
 * it starts, also quick transitions and those set for a single scene. */
static void main_channel_changed(void *, calldata_t *data)
{
	if (calldata_int(data, "channel") != 0)
		return;
	WatchMainTransition(static_cast<obs_source_t *>(calldata_ptr(data, "prev_source")), false);
	WatchMainTransition(static_cast<obs_source_t *>(calldata_ptr(data, "source")), true);
}

static void WatchMainTransitions(bool watch)
{
	signal_handler_t *sh = obs_get_signal_handler();
	if (watch)
		signal_handler_connect(sh, "channel_change", main_channel_changed, nullptr);
	else
		signal_handler_disconnect(sh, "channel_change", main_channel_changed, nullptr);
	obs_source_t *current = obs_get_output_source(0);
	WatchMainTransition(current, watch);
	obs_source_release(current);
}

/* However a canvas goes (OBS closes, another scene collection, renaming one):
 * OBS only tells after it has freed the canvas, too late for running streams */
static void canvas_destroyed(void *, calldata_t *data)
{
	if (dock && QThread::currentThread() == dock->thread())
		dock->LeaveCanvas(static_cast<obs_canvas_t *>(calldata_ptr(data, "canvas")));
}

static void frontend_event(enum obs_frontend_event event, void *)
{
	if (!dock)
		return;

	switch (event) {
	case OBS_FRONTEND_EVENT_SCENE_COLLECTION_CHANGING:
		/* OBS removes all canvases of the old collection: stop their outputs
		 * first. Nothing else here: OBS saves the old collection only after
		 * this event, so our data must still be there. */
		dock->StopCanvasTargets(QString());
		break;
	case OBS_FRONTEND_EVENT_SCENE_COLLECTION_CLEANUP:
		/* Comes on every reload (also on renaming, which sends no CHANGING),
		 * after the old collection was saved and before OBS checks that all
		 * sources were released. The canvas docks hold the scene they show. */
		dock->StopCanvasTargets(QString());
		RemoveAllCanvasDocks();
		CanvasManager::Instance()->Clear();
		ClearLegacy();
		break;
	case OBS_FRONTEND_EVENT_SCENE_CHANGED: {
		/* Coupled canvas scenes follow the scene that goes live */
		obs_source_t *program = obs_frontend_get_current_scene();
		if (program)
			CanvasManager::Instance()->FollowMainScene(QString::fromUtf8(obs_source_get_uuid(program)));
		obs_source_release(program);
		break;
	}
	case OBS_FRONTEND_EVENT_FINISHED_LOADING:
		/* The OBS sources list is filled now: canvas lists take over its
		 * row height and font (a little later, once OBS laid it out) */
		QTimer::singleShot(500, []() {
			for (const QPointer<CanvasDock> &canvasDock : canvasDocks)
				if (canvasDock)
					canvasDock->RefreshSources();
		});
		startupDone = true;
		WatchMainTransitions(true);
		/* Chat, activity and stream info from Streamer.bot */
		StreamerBot::Instance()->Start();
		SetObsStreamReady(true);
		break;
	case OBS_FRONTEND_EVENT_STREAMING_STARTING:
		WatchObsOutput();
		break;
	case OBS_FRONTEND_EVENT_STREAMING_STARTED:
		WatchObsOutput();
		/* Not when "stop all" came while OBS was still connecting */
		if (!ObsStreamStopPending())
			dock->OnMainStreamStarted();
		break;
	case OBS_FRONTEND_EVENT_STREAMING_STOPPING:
		dock->OnMainStreamStopping();
		break;
	case OBS_FRONTEND_EVENT_RECORDING_STARTED:
		dock->OnMainRecordingStarted();
		break;
	case OBS_FRONTEND_EVENT_RECORDING_STOPPING:
		dock->OnMainRecordingStopping();
		break;
	case OBS_FRONTEND_EVENT_PROFILE_CHANGING:
		StreamTarget::WaitForMainVideo(60);
		break;
	case OBS_FRONTEND_EVENT_PROFILE_CHANGED:
		/* Streams and recordings belong to the profile */
		dock->OnProfileChanged();
		AccountManager::Instance()->OnProfileChanged();
		SleepyChatProfileChanged();
		YouTubeStudioProfileChanged();
		break;
	case OBS_FRONTEND_EVENT_EXIT:
		WatchMainTransitions(false);
		CanvasManager::Instance()->DropAllTransitions();
		ForgetObsOutput();
		dock->Shutdown();
		RemoveAllCanvasDocks();
		StreamerBot::Instance()->Stop();
		if (multiChatDock)
			multiChatDock->CloseBrowser();
		if (activityDock)
			activityDock->CloseBrowser();
		for (const QPointer<PopoutChat> &feed : feedDocks)
			if (feed)
				feed->CloseBrowser();
		feedDocks.clear();
		CloseSleepyChatWindow();
		CloseYouTubeStudio();
		CloseCanvasProjectors();
		SetObsStreamReady(false);
		Http::Shutdown();
		break;
	default:
		break;
	}
}

/* Until version 1.0 the plugin was called obs-multistream: take over its
 * destinations and theme colours once. */
static void MigrateOldConfig()
{
	char *path = obs_module_config_path("");
	const QString newDir = QString::fromUtf8(path ? path : "");
	bfree(path);
	if (newDir.isEmpty())
		return;
	const QString oldDir = QDir::cleanPath(newDir + QStringLiteral("/../obs-multistream"));
	if (!QDir(oldDir).exists())
		return;
	QDir().mkpath(newDir);
	/* Streams are kept per OBS profile now; only the colours move over */
	for (const char *name : {"theme.json"}) {
		const QString from = QDir(oldDir).filePath(QString::fromLatin1(name));
		const QString to = QDir(newDir).filePath(QString::fromLatin1(name));
		if (QFile::exists(from) && !QFile::exists(to) && QFile::copy(from, to))
			obs_log(LOG_INFO, "took over %s from obs-multistream", name);
	}
}

bool obs_module_load(void)
{
	MigrateOldConfig();
	Http::GlobalInit();
	RegisterChatSource();
	/* Scenes and favourites docks, layouts and snap layouts come from DragonDock */
	DragonDockRegisterClient();
	obs_log(LOG_INFO, "plugin loaded successfully (version %s)", PLUGIN_VERSION);
	return true;
}

void obs_module_post_load(void)
{
	auto *mainWindow = static_cast<QMainWindow *>(obs_frontend_get_main_window());
	if (!mainWindow) {
		obs_log(LOG_WARNING, "no main window, dock not created");
		return;
	}
	if (!DragonDockLoaded())
		obs_log(LOG_INFO, "DragonDock is not installed: no scenes dock, favourites, layouts or snap layouts");

	/* Accounts belong to the profile, which is known now */
	AccountManager::Instance()->Load();

	dock = new MultistreamDock(mainWindow);
	if (!obs_frontend_add_dock_by_id("dragoncast-dock", obs_module_text("DockTitle"), dock)) {
		obs_log(LOG_WARNING, "could not register dock");
		delete dock;
		return;
	}
	DragonDockRegisterDock(QStringLiteral("dragoncast-dock"));

	/* Only the streams / only the recordings (the main dock shows both) */
	for (const char *kind : {"stream", "record"}) {
		const bool record = strcmp(kind, "record") == 0;
		const char *id = record ? "dragoncast-recordings" : "dragoncast-streams";
		auto *listDock = new TargetListDock(dock, QString::fromLatin1(kind), mainWindow);
		if (obs_frontend_add_dock_by_id(id, obs_module_text(record ? "Dock.Recordings" : "Dock.Streams"),
						listDock))
			DragonDockRegisterDock(QString::fromLatin1(id));
		else
			delete listDock;
	}

	/* Chat, activity and stream info from Streamer.bot */
	auto openAccounts = []() {
		if (dock)
			dock->OpenSettings(5);
	};
	struct ChatDockDef {
		const char *id;
		const char *title;
		QWidget *widget;
	};
	auto openSleepyChat = []() {
		if (dock)
			dock->OpenSettings(6);
	};
	multiChatDock = new PopoutChat(FeedCombined, openSleepyChat, mainWindow);
	activityDock = new ActivityDock(openAccounts, mainWindow);
	const ChatDockDef chatDocks[] = {
		{"dragoncast-activity", "Activity.DockTitle", activityDock},
		{"dragoncast-streaminfo", "Info.DockTitle", new StreamInfoDock(openAccounts, mainWindow)},
		{"dragoncast-multichat", "MultiChat.DockTitle", multiChatDock},
		{"dragoncast-youtubestudio", "Studio.DockTitle", CreateYouTubeStudioDock(mainWindow)},
	};
	for (const ChatDockDef &d : chatDocks) {
		if (obs_frontend_add_dock_by_id(d.id, obs_module_text(d.title), d.widget))
			DragonDockRegisterDock(QString::fromLatin1(d.id));
		else
			delete d.widget;
	}
	SyncFeedDocks();
	QObject::connect(AccountManager::Instance(), &AccountManager::MultiChatChanged, mainWindow, SyncFeedDocks);
	QObject::connect(AccountManager::Instance(), &AccountManager::StreamerBotChanged, mainWindow, []() {
		SyncFeedDocks();
		if (StreamerBot::Instance()->Active())
			CloseSleepyChatWindow();
	});

	obs_frontend_add_event_callback(frontend_event, nullptr);
	signal_handler_connect(obs_get_signal_handler(), "canvas_destroy", canvas_destroyed, nullptr);
	obs_frontend_add_save_callback(save_callback, nullptr);
	QObject::connect(CanvasManager::Instance(), &CanvasManager::CanvasesChanged, dock.data(),
			 []() { SyncCanvasDocks(); });
	/* DragonDock names the canvas layouts after the canvases */
	QObject::connect(CanvasManager::Instance(), &CanvasManager::CanvasesChanged, dock.data(),
			 []() { DragonDockSetCanvases(); });
	/* Show the dock of a newly created canvas right away; DragonDock makes a
	 * layout for it once the dock is in place */
	QObject::connect(CanvasManager::Instance(), &CanvasManager::CanvasCreated, dock.data(),
			 [](const QString &uuid) {
				 ShowCanvasDock(uuid, true);
				 DragonDockCanvasCreated(uuid, CanvasManager::Instance()->CanvasName(uuid));
			 });
	QObject::connect(CanvasManager::Instance(), &CanvasManager::CanvasRemoved, dock.data(),
			 [](const QString &uuid) { DragonDockCanvasRemoved(uuid); });
	QObject::connect(CanvasManager::Instance(), &CanvasManager::ShowDockRequested, dock.data(),
			 [](const QString &uuid) { ShowCanvasDock(uuid, false); });

	QAction *action = static_cast<QAction *>(obs_frontend_add_tools_menu_qaction(obs_module_text("Settings.Menu")));
	QObject::connect(action, &QAction::triggered, dock.data(), []() {
		if (dock)
			dock->OpenSettings();
	});
}

void obs_module_unload(void)
{
	signal_handler_disconnect(obs_get_signal_handler(), "canvas_destroy", canvas_destroyed, nullptr);
	obs_frontend_remove_event_callback(frontend_event, nullptr);
	obs_frontend_remove_save_callback(save_callback, nullptr);
	ClearLegacy();
	obs_log(LOG_INFO, "plugin unloaded");
	if (StreamTarget::EndingsAbandoned()) {
		/* OBS has saved everything. Next it frees the encoders, which would
		 * crash while the graphics driver is still stuck in one of them */
		obs_log(LOG_WARNING, "an encoder never ended: closing OBS right away");
		TerminateProcess(GetCurrentProcess(), 0);
	}
}
