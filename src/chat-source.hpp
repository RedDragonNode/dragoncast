/*
DragonCast - multistreaming plugin for OBS Studio
Copyright (C) 2026 RedDragonNode

This program is free software; you can redistribute it and/or modify
it under the terms of the GNU General Public License as published by
the Free Software Foundation; either version 2 of the License, or
(at your option) any later version.
*/

#pragma once

/* Source "DragonCast Chat": shows a SleepyChat feed chosen from the list in
 * the settings. The link itself stays in DragonCast's encrypted storage and
 * is not written into the scene collection. */
void RegisterChatSource();
