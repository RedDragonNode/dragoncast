/*
DragonCast - multistreaming plugin for OBS Studio
Copyright (C) 2026 RedDragonNode

This program is free software; you can redistribute it and/or modify
it under the terms of the GNU General Public License as published by
the Free Software Foundation; either version 2 of the License, or
(at your option) any later version.
*/

#pragma once

class QLabel;
class QWidget;

/* "Streamer.bot" page of the settings: the connection of this OBS profile */
QWidget *CreateStreamerBotPage(QWidget *parent, QLabel *title);
