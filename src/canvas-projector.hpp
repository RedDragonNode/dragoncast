/*
DragonCast - multistreaming plugin for OBS Studio
Copyright (C) 2026 RedDragonNode

This program is free software; you can redistribute it and/or modify
it under the terms of the GNU General Public License as published by
the Free Software Foundation; either version 2 of the License, or
(at your option) any later version.
*/

#pragma once

#include <obs.h>

#include <QString>

/* A projector of an extra canvas (OBS' own projectors only know the main
 * canvas): full screen on a monitor (index in QGuiApplication::screens()),
 * or in a window with monitor -1. Esc or the right-click menu closes it. */
void OpenCanvasProjector(obs_canvas_t *canvas, int monitor, const QString &title);
/* Before OBS shuts down */
void CloseCanvasProjectors();
