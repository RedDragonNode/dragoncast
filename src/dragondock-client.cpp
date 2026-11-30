/*
DragonCast - multistreaming plugin for OBS Studio
Copyright (C) 2026 RedDragonNode

This program is free software; you can redistribute it and/or modify
it under the terms of the GNU General Public License as published by
the Free Software Foundation; either version 2 of the License, or
(at your option) any later version.
*/

#include "dragondock-client.hpp"
#include "canvas-manager.hpp"

#include <obs.h>
#include <obs-module.h>

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>

static void DockClientVersion(void *, calldata_t *cd)
{
	calldata_set_int(cd, "version", 1);
}

void DragonDockRegisterClient()
{
	proc_handler_add(obs_get_proc_handler(), "void dragoncast_dock_client(out int version)", DockClientVersion,
			 nullptr);
}

bool DragonDockLoaded()
{
	return obs_get_module("dragondock") != nullptr;
}

/* Calls a DragonDock proc with string arguments; false if it is not there */
static bool Call(const char *proc, std::initializer_list<std::pair<const char *, QString>> args)
{
	calldata_t cd;
	calldata_init(&cd);
	for (const auto &a : args)
		calldata_set_string(&cd, a.first, a.second.toUtf8().constData());
	const bool ok = proc_handler_call(obs_get_proc_handler(), proc, &cd);
	calldata_free(&cd);
	return ok;
}

void DragonDockRegisterDock(const QString &id, bool editor, bool tracked)
{
	const QJsonObject options{{QStringLiteral("owner"), QStringLiteral("dragoncast")},
				  {QStringLiteral("editor"), editor},
				  {QStringLiteral("tracked"), tracked}};
	Call("dragondock_register_dock",
	     {{"id", id}, {"options", QString::fromUtf8(QJsonDocument(options).toJson(QJsonDocument::Compact))}});
}

void DragonDockUnregisterDock(const QString &id)
{
	Call("dragondock_unregister_dock", {{"id", id}});
}

void DragonDockSetCanvases()
{
	QJsonArray list;
	for (const CanvasInfo &info : CanvasManager::Instance()->Canvases())
		list.append(QJsonObject{{QStringLiteral("uuid"), info.uuid},
					{QStringLiteral("name"), CanvasManager::Instance()->CanvasName(info.uuid)}});
	Call("dragondock_set_canvases",
	     {{"canvases", QString::fromUtf8(QJsonDocument(list).toJson(QJsonDocument::Compact))}});
}

void DragonDockCanvasCreated(const QString &uuid, const QString &name)
{
	Call("dragondock_canvas_created", {{"uuid", uuid}, {"name", name}});
}

void DragonDockCanvasRemoved(const QString &uuid)
{
	Call("dragondock_canvas_removed", {{"uuid", uuid}});
}

bool DragonDockOpenSettings(const char *page)
{
	return Call("dragondock_open_settings", {{"page", QString::fromUtf8(page ? page : "")}});
}
