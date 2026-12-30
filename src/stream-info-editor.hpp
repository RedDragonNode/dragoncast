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

class QWidget;

/* "Change title, category and visibility" part of the Stream Info dock: title,
 * category with Twitch search, favourites, recent categories, visibility of
 * YouTube streams and presets. Works through
 * the action "DragonCast Stream-Info" in Streamer.bot. */
QWidget *CreateStreamInfoEditor(QWidget *parent);

/* "Public", "Unlisted" or "Private" in the user's language; empty for anything else */
QString PrivacyName(const QString &privacy);
