/*
DragonCast - multistreaming plugin for OBS Studio
Copyright (C) 2026 RedDragonNode

This program is free software; you can redistribute it and/or modify
it under the terms of the GNU General Public License as published by
the Free Software Foundation; either version 2 of the License, or
(at your option) any later version.
*/

#include "canvas-dialog.hpp"

#include <obs-module.h>

#include <QComboBox>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QSize>
#include <QSpinBox>
#include <QVBoxLayout>

#include <algorithm>

static QString T(const char *key)
{
	return QString::fromUtf8(obs_module_text(key));
}

CanvasDialog::CanvasDialog(const QString &name, int w, int h, int fpsNum, int fpsDen, bool isNew, QWidget *parent)
	: QDialog(parent)
{
	setWindowTitle(isNew ? T("Canvas.TitleAdd") : T("Canvas.TitleEdit"));
	setMinimumWidth(380);

	auto *layout = new QVBoxLayout(this);
	auto *form = new QFormLayout();
	layout->addLayout(form);

	nameEdit = new QLineEdit(name, this);
	form->addRow(T("Field.Name"), nameEdit);

	preset = new QComboBox(this);
	preset->addItem(T("Canvas.PresetVertical1080"), QSize(1080, 1920));
	preset->addItem(T("Canvas.PresetVertical720"), QSize(720, 1280));
	preset->addItem(T("Canvas.PresetSquare"), QSize(1080, 1080));
	preset->addItem(T("Canvas.PresetCustom"), QSize());
	form->addRow(T("Canvas.Preset"), preset);

	auto *sizeRow = new QHBoxLayout();
	width = new QSpinBox(this);
	width->setRange(16, 8192);
	width->setValue(w);
	height = new QSpinBox(this);
	height->setRange(16, 8192);
	height->setValue(h);
	sizeRow->addWidget(width, 1);
	sizeRow->addWidget(new QLabel(QString(QChar(0x00D7)), this));
	sizeRow->addWidget(height, 1);
	form->addRow(T("Canvas.Resolution"), sizeRow);

	fps = new QComboBox(this);
	fps->addItem(T("Canvas.FpsMain"), QSize(0, 0));
	for (const QSize &f : {QSize(24, 1), QSize(25, 1), QSize(30000, 1001), QSize(30, 1), QSize(50, 1),
			       QSize(60000, 1001), QSize(60, 1)}) {
		const double value = (double)f.width() / f.height();
		fps->addItem(QString::number(value, 'g', 4), f);
	}
	obs_video_info ovi;
	const bool haveMain = obs_get_video_info(&ovi);
	int fpsIndex = 0;
	if (!haveMain || (uint32_t)fpsNum != ovi.fps_num || (uint32_t)fpsDen != ovi.fps_den)
		fpsIndex = std::max(0, fps->findData(QSize(fpsNum, fpsDen)));
	fps->setCurrentIndex(fpsIndex);
	form->addRow(T("Canvas.Fps"), fps);

	int presetIndex = preset->findData(QSize(w, h));
	preset->setCurrentIndex(presetIndex >= 0 ? presetIndex : preset->count() - 1);
	PresetChanged();

	auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
	layout->addWidget(buttons);
	connect(buttons, &QDialogButtonBox::accepted, this, &CanvasDialog::accept);
	connect(buttons, &QDialogButtonBox::rejected, this, &CanvasDialog::reject);
	connect(preset, &QComboBox::currentIndexChanged, this, [this](int) { PresetChanged(); });
}

void CanvasDialog::PresetChanged()
{
	const QSize size = preset->currentData().toSize();
	const bool custom = !size.isValid();
	if (!custom) {
		width->setValue(size.width());
		height->setValue(size.height());
	}
	width->setEnabled(custom);
	height->setEnabled(custom);
}

void CanvasDialog::accept()
{
	if (nameEdit->text().trimmed().isEmpty()) {
		QMessageBox::warning(this, windowTitle(), T("Error.NameRequired"));
		return;
	}
	QDialog::accept();
}

QString CanvasDialog::Name() const
{
	return nameEdit->text().trimmed();
}

int CanvasDialog::Width() const
{
	return width->value();
}

int CanvasDialog::Height() const
{
	return height->value();
}

int CanvasDialog::FpsNum() const
{
	const QSize f = fps->currentData().toSize();
	if (f.width() > 0)
		return f.width();
	obs_video_info ovi;
	return obs_get_video_info(&ovi) ? (int)ovi.fps_num : 30;
}

int CanvasDialog::FpsDen() const
{
	const QSize f = fps->currentData().toSize();
	if (f.width() > 0)
		return f.height();
	obs_video_info ovi;
	return obs_get_video_info(&ovi) ? (int)ovi.fps_den : 1;
}
