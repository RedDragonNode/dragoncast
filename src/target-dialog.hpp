/*
DragonCast - multistreaming plugin for OBS Studio
Copyright (C) 2026 RedDragonNode

This program is free software; you can redistribute it and/or modify
it under the terms of the GNU General Public License as published by
the Free Software Foundation; either version 2 of the License, or
(at your option) any later version.
*/

#pragma once

#include "stream-target.hpp"

#include <QDialog>
#include <QList>

class QLineEdit;
class QCheckBox;
class QComboBox;
class QFormLayout;
class QGroupBox;
class QLabel;
class QPushButton;
class QScrollArea;
class QShowEvent;
class QTabWidget;
class QVBoxLayout;
class QWidget;
class PropertiesView;

class TargetDialog : public QDialog {
	Q_OBJECT

public:
	TargetDialog(const TargetConfig &config, bool isNew, QWidget *parent = nullptr);
	~TargetDialog() override;

	TargetConfig Result() const;

protected:
	void accept() override;
	void showEvent(QShowEvent *event) override;

private:
	void BuildStreamSection(QVBoxLayout *layout);
	void BuildOutputSection(QVBoxLayout *streamingLayout, QVBoxLayout *audioLayout);
	void BuildRecordSection(QVBoxLayout *layout);
	void BuildRecordTracks(QFormLayout *form, QWidget *parent);
	QVBoxLayout *AddTab(const QString &title);

	bool IsCustomService() const;
	bool IsKickService() const;
	/* Own encoder settings: custom encoder, or any encoder on an extra canvas */
	bool UsesOwnSettings() const;
	void ServiceChanged();
	void UpdateServiceRows();
	void UpdateUrlHint();
	void UpdateEncoderFields();
	void VideoEncoderChanged();
	void AudioEncoderChanged();
	bool ParseResolution(int &w, int &h) const;
	void ScheduleAdjustSize(bool allowShrink);
	void AdjustSize(bool allowShrink);

	TargetConfig config;
	bool newTarget;
	QScrollArea *scroll = nullptr;
	QTabWidget *tabs;
	QList<QScrollArea *> tabScrolls;
	bool adjustPending = false;
	bool adjustShrink = false;
	bool sized = false;

	/* rtmp_common properties: provide OBS' service and server lists */
	obs_properties_t *serviceProps = nullptr;
	obs_data_t *commonSettings = nullptr;
	QString lastAutoName;

	/* Stream */
	QLineEdit *nameEdit = nullptr;
	QFormLayout *streamForm = nullptr;
	QComboBox *serviceCombo = nullptr;
	QComboBox *serverCombo = nullptr;
	QLineEdit *serverEdit = nullptr;
	QLabel *urlHint = nullptr;
	QLineEdit *keyEdit = nullptr;
	QCheckBox *showKey = nullptr;
	QPushButton *keyLink = nullptr;
	QCheckBox *useAuth = nullptr;
	QLineEdit *username = nullptr;
	QLineEdit *password = nullptr;
	QCheckBox *autoStart = nullptr;

	/* Output */
	QComboBox *canvasCombo;
	QComboBox *encoderMode;
	QWidget *customGroup;
	QComboBox *audioTrack = nullptr;
	QList<QCheckBox *> trackChecks;  /* recording: OBS tracks 1-6 */
	QList<QCheckBox *> sourceChecks; /* recording: mixer sources (property "uuid") */
	int CheckedTrackCount() const;
	QComboBox *videoEncoder;
	QCheckBox *rescale;
	QComboBox *resolution;
	QGroupBox *videoBox;
	QVBoxLayout *videoBoxLayout;
	PropertiesView *videoView = nullptr;
	QComboBox *audioEncoder;
	QGroupBox *audioBox;
	QVBoxLayout *audioBoxLayout;
	PropertiesView *audioView = nullptr;
	QWidget *audioCustom;
	QLabel *audioSharedNote;
	QLabel *canvasSharedNote;

	/* Recording */
	QLineEdit *recordPath = nullptr;
	QCheckBox *recordNoSpace = nullptr;
	QComboBox *recordFormat = nullptr;
	QLineEdit *recordFilename = nullptr;
	QLineEdit *recordMuxer = nullptr;
};
