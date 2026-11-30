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

#include <QWidget>

class QFormLayout;
class QVBoxLayout;

/*
 * Small generic editor for obs_properties_t, used for encoder settings.
 * It shows the same settings that OBS shows in its own output settings,
 * including the modified callbacks that hide/show dependent fields.
 */
class PropertiesView : public QWidget {
	Q_OBJECT

public:
	/* Takes ownership of props; adds a reference to settings. */
	PropertiesView(obs_properties_t *props, obs_data_t *settings, QWidget *parent = nullptr);
	~PropertiesView() override;

	obs_data_t *Settings() const { return settings; }

signals:
	void Rebuilt();

private:
	void Rebuild();
	void ScheduleRebuild();
	void AddProperties(obs_properties_t *group, QFormLayout *form);
	void AddProperty(obs_property_t *p, QFormLayout *form);
	void Changed(obs_property_t *p);

	obs_properties_t *props;
	obs_data_t *settings;
	QVBoxLayout *mainLayout;
	QWidget *content = nullptr;
	bool rebuildPending = false;
};
