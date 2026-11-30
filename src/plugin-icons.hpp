/*
DragonCast - multistreaming plugin for OBS Studio
Copyright (C) 2026 RedDragonNode

This program is free software; you can redistribute it and/or modify
it under the terms of the GNU General Public License as published by
the Free Software Foundation; either version 2 of the License, or
(at your option) any later version.
*/

#pragma once

#include <QIcon>
#include <QString>

/* An icon from the plugin's data folder, e.g. "icons/remove.svg" */
QIcon PluginIcon(const char *file);
/* data/icons/lay-<id>.svg (star, canvas, …), the default one if missing */
QIcon LayoutIcon(const QString &id);
