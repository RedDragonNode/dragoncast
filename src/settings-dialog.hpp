/*
DragonCast - multistreaming plugin for OBS Studio
Copyright (C) 2026 RedDragonNode

This program is free software; you can redistribute it and/or modify
it under the terms of the GNU General Public License as published by
the Free Software Foundation; either version 2 of the License, or
(at your option) any later version.
*/

#pragma once

#include <QDialog>

class MultistreamDock;
class StreamTarget;
class QListWidget;
class QPushButton;
class QLabel;
class QCheckBox;
class QComboBox;
class QSpinBox;

/* Settings window (Tools menu or the dock's gear button): destinations and
 * canvases are managed here, the dock only starts and stops them. */
class SettingsDialog : public QDialog {
	Q_OBJECT

public:
	SettingsDialog(MultistreamDock *dock, QWidget *parent = nullptr);

	void ShowPage(int page);

protected:
	void showEvent(QShowEvent *event) override;
	/* Back from OBS' settings: the OBS sign-in may have changed */
	void changeEvent(QEvent *event) override;

private:
	/* kind 0 = streams, 1 = recordings */
	QWidget *CreateTargetsPage(int kind);
	QWidget *CreateCanvasPage();
	QWidget *CreateDesignPage();
	QWidget *CreateLayoutsPage();

	void RefreshTargets();
	void RefreshTargets(int kind);
	void UpdateTargetButtons();
	void UpdateTargetButtons(int kind);
	StreamTarget *SelectedTarget(int kind) const;
	static QString KindId(int kind);

	void RefreshCanvases();
	void UpdateCanvasButtons();
	QString SelectedCanvas() const;
	void AddCanvas();
	void EditCanvas();
	void DeleteCanvas();

	MultistreamDock *dock;
	QListWidget *nav;

	QListWidget *targetList[2];
	/* The OBS stream, when OBS itself is signed in to a platform */
	QPushButton *obsStream = nullptr;
	QLabel *obsStreamTitle = nullptr;
	QLabel *obsStreamInfo = nullptr;
	void UpdateObsStream();
	/* Streams: start all at once or one after the other */
	QComboBox *startMode = nullptr;
	QSpinBox *startDelay = nullptr;
	QWidget *startDelayRow = nullptr;
	void UpdateStartMode();
	QPushButton *targetEdit[2];
	QPushButton *targetDuplicate[2];
	QPushButton *targetDelete[2];
	QPushButton *targetUp[2];
	QPushButton *targetDown[2];

	QListWidget *canvasList;
	QPushButton *canvasEdit;
	QPushButton *canvasDelete;
	QPushButton *canvasShow;
	QPushButton *canvasUp;
	QPushButton *canvasDown;

	bool centered = false;
};
