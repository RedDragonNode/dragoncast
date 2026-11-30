/*
DragonCast - multistreaming plugin for OBS Studio
Copyright (C) 2026 RedDragonNode

This program is free software; you can redistribute it and/or modify
it under the terms of the GNU General Public License as published by
the Free Software Foundation; either version 2 of the License, or
(at your option) any later version.
*/

#include "plugin-icons.hpp"

#include <obs-module.h>

QIcon PluginIcon(const char *file)
{
	char *path = obs_module_file(file);
	const QString filePath = QString::fromUtf8(path ? path : "");
	bfree(path);
	return filePath.isEmpty() ? QIcon() : QIcon(filePath);
}

QIcon LayoutIcon(const QString &id)
{
	const QByteArray file = QStringLiteral("icons/lay-%1.svg").arg(id).toUtf8();
	QIcon icon = PluginIcon(file.constData());
	return icon.isNull() ? PluginIcon("icons/lay-default.svg") : icon;
}
