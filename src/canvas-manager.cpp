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

#include <algorithm>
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

	obs_source_t *current = obs_canvas_get_channel(canvas, 0);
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
		obs_source_t *current = obs_canvas_get_channel(canvas, 0);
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
		obs_data_array_push_back(array, item);
		obs_data_release(item);
	}
	obs_data_set_array(data, "canvases", array);
	obs_data_array_release(array);
}

void CanvasManager::Load(obs_data_t *data)
{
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
		obs_data_release(item);

		if (info.width < 16 || info.height < 16 || info.fpsNum < 1 || info.fpsDen < 1)
			continue;

		obs_canvas_t *canvas = GetCanvas(info.uuid);
		if (!canvas)
			continue;
		obs_canvas_release(canvas);

		Apply(info);
		canvases.append(info);
	}
	obs_data_array_release(array);

	emit CanvasesChanged();
}

void CanvasManager::Clear()
{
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

void CanvasManager::FollowMainScene(const QString &obsScene)
{
	for (CanvasInfo &info : canvases) {
		const QString target = info.links.value(obsScene);
		if (target.isEmpty())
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
			obs_canvas_set_channel(canvas, 0, find.found);
			info.activeScene = QString::fromUtf8(obs_source_get_name(find.found));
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
