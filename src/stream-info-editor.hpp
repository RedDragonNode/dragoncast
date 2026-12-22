/*
DragonCast - multistreaming plugin for OBS Studio
Copyright (C) 2026 RedDragonNode

This program is free software; you can redistribute it and/or modify
it under the terms of the GNU General Public License as published by
the Free Software Foundation; either version 2 of the License, or
(at your option) any later version.
*/

#pragma once

class QWidget;

/* "Change title and category" part of the Stream Info dock: title, category
 * with Twitch search, favourites, recent categories and presets. Works through
 * the action "DragonCast Stream-Info" in Streamer.bot. */
QWidget *CreateStreamInfoEditor(QWidget *parent);
