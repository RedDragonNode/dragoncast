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

class QComboBox;
class QLineEdit;
class QSpinBox;

/* Create or edit an additional canvas: name, size preset or own size, FPS */
class CanvasDialog : public QDialog {
	Q_OBJECT

public:
	CanvasDialog(const QString &name, int width, int height, int fpsNum, int fpsDen, bool isNew,
		     QWidget *parent = nullptr);

	QString Name() const;
	int Width() const;
	int Height() const;
	int FpsNum() const;
	int FpsDen() const;

protected:
	void accept() override;

private:
	void PresetChanged();

	QLineEdit *nameEdit;
	QComboBox *preset;
	QSpinBox *width;
	QSpinBox *height;
	QComboBox *fps;
};
