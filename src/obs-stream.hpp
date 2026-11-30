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
#include <QStringList>

/* OBS' own stream of the current profile when OBS itself is signed in to a
 * platform (Settings → Stream → connect account) */
struct ObsStreamInfo {
	bool signedIn = false;
	/* "Twitch", "YouTube - RTMPS", … */
	QString service;
	/* Account or channel name, may be empty */
	QString account;
	/* Enhanced Broadcasting (multitrack video) and its extra canvas */
	bool enhanced = false;
	QString extraCanvas;
};

ObsStreamInfo ReadObsStream();
/* One line each: account, Enhanced Broadcasting, its canvas */
QStringList ObsStreamLines(const ObsStreamInfo &info, bool withAccount);
/* OBS' outputs exist only once it has finished loading: before that, its
 * stream must not be asked for */
void SetObsStreamReady(bool ready);
bool ObsStreamReady();
/* Opens OBS' settings on its "Stream" page */
void OpenObsStreamSettings();
