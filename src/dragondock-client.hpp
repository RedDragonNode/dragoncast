/*
DragonCast - multistreaming plugin for OBS Studio
Copyright (C) 2026 RedDragonNode

This program is free software; you can redistribute it and/or modify
it under the terms of the GNU General Public License as published by
the Free Software Foundation; either version 2 of the License, or
(at your option) any later version.
*/

#pragma once

#include <QString>

/* DragonDock (own plugin) provides the scenes and favourites docks, the
 * layout bar, layouts and snap layouts. DragonCast only talks to it through
 * libobs' global proc handler (dragondock/docs/integration.md, version 1);
 * without DragonDock every call simply does nothing. */

/* obs_module_load: tells DragonDock that DragonCast leaves the docks to it */
void DragonDockRegisterClient();

bool DragonDockLoaded();
/* A dock of DragonCast added with obs_frontend_add_dock_by_id. editor: offer
 * it in the dock layout editor; tracked: count it for "changed since saved" */
void DragonDockRegisterDock(const QString &id, bool editor = true, bool tracked = true);
void DragonDockUnregisterDock(const QString &id);
/* The full list of DragonCast's canvases (after any change) */
void DragonDockSetCanvases();
/* A canvas the user just made (its dock is shown) / deleted */
void DragonDockCanvasCreated(const QString &uuid, const QString &name);
void DragonDockCanvasRemoved(const QString &uuid);
/* Tools → DragonDock Settings, page "layouts", "design" or empty; false
 * without DragonDock */
bool DragonDockOpenSettings(const char *page);
