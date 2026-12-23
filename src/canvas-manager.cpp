/*
DragonCast - multistreaming plugin for OBS Studio
Copyright (C) 2026 RedDragonNode

This program is free software; you can redistribute it and/or modify
it under the terms of the GNU General Public License as published by
the Free Software Foundation; either version 2 of the License, or
(at your option) any later version.
*/

#include "canvas-manager.hpp"

#include <obs-module.h>
#include <obs-frontend-api.h>
#include <plugin-support.h>

#include <QFileInfo>
#include <QStringList>

#include <algorithm>
#include <cstring>
#include <utility>

CanvasManager *CanvasManager::Instance()
{
	static CanvasManager *instance = new CanvasManager();
	return instance;
}

const CanvasInfo *CanvasManager::Find(const QString &uuid) const
{
	for (const CanvasInfo &info : canvases)
		if (info.uuid == uuid)
			return &info;
	return nullptr;
}

obs_canvas_t *CanvasManager::GetCanvas(const QString &uuid) const
{
	if (uuid.isEmpty())
		return nullptr;
	obs_canvas_t *canvas = obs_get_canvas_by_uuid(uuid.toUtf8().constData());
	if (canvas && obs_canvas_removed(canvas)) {
		obs_canvas_release(canvas);
		return nullptr;
	}
	return canvas;
}

QString CanvasManager::CanvasName(const QString &uuid) const
{
	obs_canvas_t *canvas = GetCanvas(uuid);
	if (!canvas)
		return QString();
	const QString name = QString::fromUtf8(obs_canvas_get_name(canvas));
	obs_canvas_release(canvas);
	return name;
}

bool CanvasManager::FillVideoInfo(obs_video_info &ovi, int width, int height, int fpsNum, int fpsDen)
{
	if (!obs_get_video_info(&ovi))
		return false;
	ovi.base_width = (uint32_t)width;
	ovi.base_height = (uint32_t)height;
	ovi.output_width = (uint32_t)width;
	ovi.output_height = (uint32_t)height;
	ovi.fps_num = (uint32_t)std::max(1, fpsNum);
	ovi.fps_den = (uint32_t)std::max(1, fpsDen);
	return true;
}

static bool SetChannelScene(void *param, obs_source_t *scene)
{
	auto *data = static_cast<std::pair<obs_canvas_t *, QString> *>(param);
	if (QString::fromUtf8(obs_source_get_name(scene)) == data->second) {
		obs_canvas_set_channel(data->first, 0, scene);
		data->second.clear();
		return false;
	}
	return true;
}

static bool SetFirstScene(void *param, obs_source_t *scene)
{
	obs_canvas_set_channel(static_cast<obs_canvas_t *>(param), 0, scene);
	return false;
}

/* Give a loaded canvas its video mix and select its active scene */
void CanvasManager::Apply(CanvasInfo &info)
{
	obs_canvas_t *canvas = GetCanvas(info.uuid);
	if (!canvas)
		return;

	obs_video_info ovi;
	if (FillVideoInfo(ovi, info.width, info.height, info.fpsNum, info.fpsDen)) {
		if (!obs_canvas_reset_video(canvas, &ovi))
			obs_log(LOG_WARNING, "Could not set video for canvas '%s'", obs_canvas_get_name(canvas));
	}

	obs_source_t *current = CurrentScene(canvas);
	if (!current) {
		std::pair<obs_canvas_t *, QString> data(canvas, info.activeScene);
		if (!info.activeScene.isEmpty())
			obs_canvas_enum_scenes(canvas, SetChannelScene, &data);
		if (info.activeScene.isEmpty() || !data.second.isEmpty())
			obs_canvas_enum_scenes(canvas, SetFirstScene, canvas);
	}
	obs_source_release(current);
	obs_canvas_release(canvas);
}

void CanvasManager::Save(obs_data_t *data)
{
	obs_data_array_t *array = obs_data_array_create();
	for (CanvasInfo &info : canvases) {
		obs_canvas_t *canvas = GetCanvas(info.uuid);
		if (!canvas)
			continue;
		obs_source_t *current = CurrentScene(canvas);
		if (current)
			info.activeScene = QString::fromUtf8(obs_source_get_name(current));
		obs_source_release(current);
		obs_canvas_release(canvas);

		obs_data_t *item = obs_data_create();
		obs_data_set_string(item, "uuid", info.uuid.toUtf8().constData());
		obs_data_set_int(item, "width", info.width);
		obs_data_set_int(item, "height", info.height);
		obs_data_set_int(item, "fps_num", info.fpsNum);
		obs_data_set_int(item, "fps_den", info.fpsDen);
		obs_data_set_string(item, "active_scene", info.activeScene.toUtf8().constData());
		obs_data_set_string(item, "scene_tree", info.sceneTree.toUtf8().constData());
		obs_data_set_string(item, "dock_state", info.dockState.toUtf8().constData());
		obs_data_t *links = obs_data_create();
		for (auto it = info.links.cbegin(); it != info.links.cend(); ++it)
			obs_data_set_string(links, it.key().toUtf8().constData(), it.value().toUtf8().constData());
		obs_data_set_obj(item, "links", links);
		obs_data_release(links);
		obs_data_set_int(item, "transition", info.transition.type);
		obs_data_set_int(item, "fade_ms", info.transition.fadeMs);
		obs_data_set_string(item, "stinger_path", info.transition.stingerPath.toUtf8().constData());
		obs_data_set_int(item, "stinger_point_ms", info.transition.stingerPointMs);
		obs_data_array_push_back(array, item);
		obs_data_release(item);
	}
	obs_data_set_array(data, "canvases", array);
	obs_data_array_release(array);
}

void CanvasManager::Load(obs_data_t *data)
{
	DropAllTransitions();
	canvases.clear();

	obs_data_array_t *array = data ? obs_data_get_array(data, "canvases") : nullptr;
	const size_t count = obs_data_array_count(array);
	for (size_t i = 0; i < count; i++) {
		obs_data_t *item = obs_data_array_item(array, i);
		CanvasInfo info;
		info.uuid = QString::fromUtf8(obs_data_get_string(item, "uuid"));
		info.width = (int)obs_data_get_int(item, "width");
		info.height = (int)obs_data_get_int(item, "height");
		info.fpsNum = (int)obs_data_get_int(item, "fps_num");
		info.fpsDen = (int)obs_data_get_int(item, "fps_den");
		info.activeScene = QString::fromUtf8(obs_data_get_string(item, "active_scene"));
		info.sceneTree = QString::fromUtf8(obs_data_get_string(item, "scene_tree"));
		info.dockState = QString::fromUtf8(obs_data_get_string(item, "dock_state"));
		obs_data_t *links = obs_data_get_obj(item, "links");
		for (obs_data_item_t *link = links ? obs_data_first(links) : nullptr; link; obs_data_item_next(&link))
			info.links.insert(QString::fromUtf8(obs_data_item_get_name(link)),
					  QString::fromUtf8(obs_data_item_get_string(link)));
		obs_data_release(links);
		/* Collections saved before canvas transitions: cut, as before */
		obs_data_set_default_int(item, "fade_ms", info.transition.fadeMs);
		obs_data_set_default_int(item, "stinger_point_ms", info.transition.stingerPointMs);
		const int type = (int)obs_data_get_int(item, "transition");
		if (type == CanvasTransition::Fade || type == CanvasTransition::Stinger)
			info.transition.type = (CanvasTransition::Type)type;
		info.transition.fadeMs = (int)obs_data_get_int(item, "fade_ms");
		info.transition.stingerPath = QString::fromUtf8(obs_data_get_string(item, "stinger_path"));
		info.transition.stingerPointMs = (int)obs_data_get_int(item, "stinger_point_ms");
		obs_data_release(item);

		if (info.width < 16 || info.height < 16 || info.fpsNum < 1 || info.fpsDen < 1)
			continue;

		obs_canvas_t *canvas = GetCanvas(info.uuid);
		if (!canvas)
			continue;
		obs_canvas_release(canvas);

		Apply(info);
		canvases.append(info);
		/* Create it now, so a stinger has its first frame ready */
		TransitionSource(info);
	}
	obs_data_array_release(array);

	emit CanvasesChanged();
}

void CanvasManager::Clear()
{
	/* OBS checks that all sources are released */
	DropAllTransitions();
	if (canvases.isEmpty())
		return;
	canvases.clear();
	emit CanvasesChanged();
}

QString CanvasManager::CreateCanvas(const QString &name, int width, int height, int fpsNum, int fpsDen)
{
	obs_video_info ovi;
	if (!FillVideoInfo(ovi, width, height, fpsNum, fpsDen))
		return QString();

	/* Like the main canvas, but its audio is not mixed into the main output */
	obs_canvas_t *canvas = obs_frontend_add_canvas(name.toUtf8().constData(), &ovi, ACTIVATE | SCENE_REF);
	if (!canvas)
		return QString();

	CanvasInfo info;
	info.uuid = QString::fromUtf8(obs_canvas_get_uuid(canvas));
	info.width = width;
	info.height = height;
	info.fpsNum = fpsNum;
	info.fpsDen = fpsDen;

	/* Start with one scene, like a new scene collection */
	obs_scene_t *scene = obs_canvas_scene_create(canvas, obs_module_text("Canvas.DefaultScene"));
	if (scene) {
		obs_canvas_set_channel(canvas, 0, obs_scene_get_source(scene));
		info.activeScene = QString::fromUtf8(obs_source_get_name(obs_scene_get_source(scene)));
		obs_scene_release(scene);
	}

	/* obs_frontend_add_canvas returns a new reference; OBS keeps its own */
	obs_canvas_release(canvas);

	canvases.append(info);
	emit CanvasesChanged();
	emit CanvasCreated(info.uuid);
	return info.uuid;
}

bool CanvasManager::UpdateCanvas(const QString &uuid, const QString &name, int width, int height, int fpsNum,
				 int fpsDen)
{
	for (CanvasInfo &info : canvases) {
		if (info.uuid != uuid)
			continue;

		obs_canvas_t *canvas = GetCanvas(uuid);
		if (!canvas)
			return false;

		obs_canvas_set_name(canvas, name.toUtf8().constData());

		bool ok = true;
		if (info.width != width || info.height != height || info.fpsNum != fpsNum || info.fpsDen != fpsDen) {
			emit CanvasAboutToChange(uuid);
			FinishTransition(uuid);
			obs_video_info ovi;
			ok = FillVideoInfo(ovi, width, height, fpsNum, fpsDen) && obs_canvas_reset_video(canvas, &ovi);
			if (ok) {
				info.width = width;
				info.height = height;
				info.fpsNum = fpsNum;
				info.fpsDen = fpsDen;
			}
		}
		obs_canvas_release(canvas);
		emit CanvasesChanged();
		return ok;
	}
	return false;
}

static bool RemoveScene(void *, obs_source_t *scene)
{
	obs_source_remove(scene);
	return true;
}

void CanvasManager::MoveCanvas(const QString &uuid, int delta)
{
	for (int i = 0; i < canvases.size(); i++) {
		if (canvases[i].uuid != uuid)
			continue;
		const int to = i + delta;
		if (to < 0 || to >= canvases.size())
			return;
		canvases.move(i, to);
		emit CanvasesChanged();
		return;
	}
}

void CanvasManager::RemoveCanvas(const QString &uuid)
{
	emit CanvasAboutToChange(uuid);
	DropTransition(uuid);

	obs_canvas_t *canvas = GetCanvas(uuid);
	if (canvas) {
		obs_canvas_set_channel(canvas, 0, nullptr);
		obs_canvas_enum_scenes(canvas, RemoveScene, nullptr);
		obs_frontend_remove_canvas(canvas);
		obs_canvas_release(canvas);
	}

	for (int i = 0; i < canvases.size(); i++) {
		if (canvases[i].uuid == uuid) {
			canvases.removeAt(i);
			break;
		}
	}
	emit CanvasesChanged();
	emit CanvasRemoved(uuid);
}

void CanvasManager::SetDockState(const QString &uuid, const QString &json)
{
	for (CanvasInfo &info : canvases)
		if (info.uuid == uuid)
			info.dockState = json;
}

void CanvasManager::SetSceneTree(const QString &uuid, const QString &json)
{
	for (CanvasInfo &info : canvases)
		if (info.uuid == uuid)
			info.sceneTree = json;
}

void CanvasManager::SetLink(const QString &uuid, const QString &obsScene, const QString &canvasScene)
{
	for (CanvasInfo &info : canvases) {
		if (info.uuid != uuid)
			continue;
		if (canvasScene.isEmpty())
			info.links.remove(obsScene);
		else
			info.links.insert(obsScene, canvasScene);
		emit LinksChanged(uuid);
	}
}

/* ---- Transitions ---- */

CanvasManager::CanvasManager()
{
	/* Transitions end on the graphics or audio thread; looking after them here
	 * keeps all changes of the canvases on the UI thread */
	transitionTimer.setInterval(50);
	connect(&transitionTimer, &QTimer::timeout, this, &CanvasManager::CheckTransitions);
}

obs_source_t *CanvasManager::CurrentScene(obs_canvas_t *canvas)
{
	obs_source_t *source = canvas ? obs_canvas_get_channel(canvas, 0) : nullptr;
	if (!source || obs_source_get_type(source) != OBS_SOURCE_TYPE_TRANSITION)
		return source;
	obs_source_t *scene = obs_transition_get_active_source(source);
	obs_source_release(source);
	return scene;
}

void CanvasManager::SetTransition(const QString &uuid, const CanvasTransition &transition)
{
	for (CanvasInfo &info : canvases) {
		if (info.uuid != uuid)
			continue;
		DropTransition(uuid);
		info.transition = transition;
		/* Create it now, so a stinger has its first frame ready */
		TransitionSource(info);
	}
}

/* The OBS transition of a canvas, or nullptr to cut */
obs_source_t *CanvasManager::TransitionSource(const CanvasInfo &info)
{
	const CanvasTransition &t = info.transition;
	if (t.type == CanvasTransition::Cut)
		return nullptr;
	if (t.type == CanvasTransition::Stinger && !QFileInfo::exists(t.stingerPath)) {
		obs_log(LOG_WARNING, "Stinger video of a canvas not found: '%s'", t.stingerPath.toUtf8().constData());
		return nullptr;
	}

	TransitionState &state = transitions[info.uuid];
	if (!state.source) {
		obs_data_t *settings = obs_data_create();
		if (t.type == CanvasTransition::Stinger) {
			obs_data_set_string(settings, "path", t.stingerPath.toUtf8().constData());
			obs_data_set_int(settings, "transition_point", t.stingerPointMs);
			/* Hardware decoders drop the transparency of WebM videos */
			obs_data_set_bool(settings, "hw_decode", false);
		}
		state.source = obs_source_create_private(t.type == CanvasTransition::Stinger ? "obs_stinger_transition"
											     : "fade_transition",
							 "DragonCast canvas transition", settings);
		obs_data_release(settings);
		if (!state.source)
			return nullptr;
		obs_transition_set_scale_type(state.source, OBS_TRANSITION_SCALE_ASPECT);
		obs_transition_set_alignment(state.source, OBS_ALIGN_CENTER);
	}
	obs_transition_set_size(state.source, (uint32_t)info.width, (uint32_t)info.height);
	return state.source;
}

void CanvasManager::SwitchScene(const QString &uuid, obs_source_t *scene)
{
	const CanvasInfo *info = Find(uuid);
	obs_canvas_t *canvas = info && scene ? GetCanvas(uuid) : nullptr;
	if (!canvas)
		return;

	obs_source_t *current = CurrentScene(canvas);
	if (current != scene) {
		obs_source_t *transition = current ? TransitionSource(*info) : nullptr;
		bool started = false;
		if (transition) {
			TransitionState &state = transitions[uuid];
			obs_source_t *shown = obs_canvas_get_channel(canvas, 0);
			if (shown != transition) {
				/* Clean start, also if the scene was replaced while it ran */
				FinishTransition(uuid);
				obs_transition_set(transition, current);
				obs_canvas_set_channel(canvas, 0, transition);
			}
			obs_source_release(shown);
			started = obs_transition_start(transition, OBS_TRANSITION_MODE_AUTO,
						       (uint32_t)std::max(1, info->transition.fadeMs), scene);
			state.running = true;
			state.overdue.invalidate();
			transitionTimer.start();
		}
		if (!started) {
			obs_canvas_set_channel(canvas, 0, scene);
			FinishTransition(uuid);
		}
		SetActiveScene(uuid, QString::fromUtf8(obs_source_get_name(scene)));
		obs_log(LOG_DEBUG, "canvas '%s' switches to '%s' (%s)", obs_canvas_get_name(canvas),
			obs_source_get_name(scene), started ? "transition" : "cut");
	}
	obs_source_release(current);
	obs_canvas_release(canvas);
}

void CanvasManager::FinishTransition(const QString &uuid)
{
	auto it = transitions.find(uuid);
	if (it == transitions.end() || !it->source || !it->running)
		return;
	it->running = false;

	/* Put the scene itself back in its place */
	if (obs_canvas_t *canvas = GetCanvas(uuid)) {
		obs_source_t *shown = obs_canvas_get_channel(canvas, 0);
		if (shown == it->source) {
			obs_source_t *scene = obs_transition_get_active_source(it->source);
			obs_canvas_set_channel(canvas, 0, scene);
			obs_source_release(scene);
		}
		obs_source_release(shown);
		obs_canvas_release(canvas);
	}
	if (obs_transition_is_active(it->source))
		obs_transition_force_stop(it->source);
	/* Keeps no reference to the scenes */
	obs_transition_clear(it->source);
}

void CanvasManager::DropTransition(const QString &uuid)
{
	FinishTransition(uuid);
	obs_source_release(transitions.take(uuid).source);
}

void CanvasManager::DropAllTransitions()
{
	const QStringList uuids = transitions.keys();
	for (const QString &uuid : uuids)
		DropTransition(uuid);
}

void CanvasManager::CheckTransitions()
{
	bool running = false;
	const QStringList uuids = transitions.keys();
	for (const QString &uuid : uuids) {
		TransitionState &state = transitions[uuid];
		if (!state.running)
			continue;
		bool done = !obs_transition_is_active(state.source);
		if (!done && obs_transition_get_time(state.source) >= 1.0f) {
			if (!state.overdue.isValid())
				state.overdue.start();
			done = state.overdue.elapsed() > 500;
		}
		if (done)
			FinishTransition(uuid);
		else
			running = true;
	}
	if (!running)
		transitionTimer.stop();
}

void CanvasManager::FollowMainScene(const QString &obsScene)
{
	Follow(obsScene, false);
}

void CanvasManager::FollowMainTransition()
{
	/* Moving the T-bar by hand can still be taken back: wait for the result */
	if (obs_frontend_preview_program_mode_active() && obs_frontend_get_tbar_position() > 0)
		return;

	obs_source_t *transition = obs_get_output_source(0);
	if (transition && obs_source_get_type(transition) == OBS_SOURCE_TYPE_TRANSITION &&
	    obs_transition_is_active(transition)) {
		if (obs_source_t *target = obs_transition_get_source(transition, OBS_TRANSITION_SOURCE_B)) {
			/* Studio mode shows a copy of the scene: find the original by name */
			QString uuid = QString::fromUtf8(obs_source_get_uuid(target));
			obs_frontend_source_list scenes = {};
			obs_frontend_get_scenes(&scenes);
			for (size_t i = 0; i < scenes.sources.num; i++)
				if (!strcmp(obs_source_get_name(scenes.sources.array[i]), obs_source_get_name(target)))
					uuid = QString::fromUtf8(obs_source_get_uuid(scenes.sources.array[i]));
			obs_frontend_source_list_free(&scenes);
			obs_source_release(target);
			Follow(uuid, true);
		}
	}
	obs_source_release(transition);
}

void CanvasManager::Follow(const QString &obsScene, bool onlyWithTransition)
{
	for (const CanvasInfo &info : Canvases()) {
		const QString target = info.links.value(obsScene);
		if (target.isEmpty() || (onlyWithTransition && info.transition.type == CanvasTransition::Cut))
			continue;
		obs_canvas_t *canvas = GetCanvas(info.uuid);
		if (!canvas)
			continue;

		struct Find {
			QByteArray uuid;
			obs_source_t *found = nullptr;
		} find{target.toUtf8()};
		obs_canvas_enum_scenes(
			canvas,
			[](void *param, obs_source_t *src) {
				auto *f = static_cast<Find *>(param);
				if (f->uuid == obs_source_get_uuid(src)) {
					f->found = obs_source_get_ref(src);
					return false;
				}
				return true;
			},
			&find);
		if (find.found) {
			SwitchScene(info.uuid, find.found);
			obs_source_release(find.found);
		}
		obs_canvas_release(canvas);
	}
}

void CanvasManager::SetActiveScene(const QString &uuid, const QString &sceneName)
{
	for (CanvasInfo &info : canvases)
		if (info.uuid == uuid)
			info.activeScene = sceneName;
}
