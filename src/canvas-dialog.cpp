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
#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QPushButton>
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
	form = new QFormLayout();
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

	transition = new QComboBox(this);
	transition->addItem(T("Canvas.TransitionCut"), CanvasTransition::Cut);
	transition->addItem(T("Canvas.TransitionFade"), CanvasTransition::Fade);
	transition->addItem(T("Canvas.TransitionStinger"), CanvasTransition::Stinger);
	transition->setToolTip(T("Canvas.TransitionTip"));
	form->addRow(T("Canvas.Transition"), transition);

	fadeMs = new QSpinBox(this);
	fadeMs->setRange(50, 20000);
	fadeMs->setSingleStep(50);
	fadeMs->setSuffix(QStringLiteral(" ms"));
	form->addRow(T("Canvas.TransitionDuration"), fadeMs);

	stingerRow = new QHBoxLayout();
	stingerPath = new QLineEdit(this);
	auto *browse = new QPushButton(T("Canvas.StingerBrowse"), this);
	stingerRow->addWidget(stingerPath, 1);
	stingerRow->addWidget(browse);
	form->addRow(T("Canvas.StingerFile"), stingerRow);

	stingerPoint = new QSpinBox(this);
	stingerPoint->setRange(0, 120000);
	stingerPoint->setSingleStep(50);
	stingerPoint->setSuffix(QStringLiteral(" ms"));
	stingerPoint->setToolTip(T("Canvas.StingerPointTip"));
	form->addRow(T("Canvas.StingerPoint"), stingerPoint);

	connect(browse, &QPushButton::clicked, this, &CanvasDialog::BrowseStinger);
	connect(transition, &QComboBox::currentIndexChanged, this, [this](int) { TransitionChanged(); });
	SetTransition(CanvasTransition());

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

void CanvasDialog::TransitionChanged()
{
	const int type = transition->currentData().toInt();
	form->setRowVisible(fadeMs, type == CanvasTransition::Fade);
	form->setRowVisible(stingerRow, type == CanvasTransition::Stinger);
	form->setRowVisible(stingerPoint, type == CanvasTransition::Stinger);
	/* No empty space where rows were hidden */
	if (isVisible()) {
		layout()->activate();
		resize(size().width(), sizeHint().height());
	}
}

void CanvasDialog::BrowseStinger()
{
	const QString file = QFileDialog::getOpenFileName(
		this, T("Canvas.StingerFile"), stingerPath->text(),
		T("Canvas.StingerFilter") + QStringLiteral(" (*.webm *.mov *.mp4 *.mkv *.avi *.gif)"));
	if (!file.isEmpty())
		stingerPath->setText(QDir::toNativeSeparators(file));
}

void CanvasDialog::SetTransition(const CanvasTransition &t)
{
	transition->setCurrentIndex(std::max(0, transition->findData(t.type)));
	fadeMs->setValue(t.fadeMs);
	stingerPath->setText(QDir::toNativeSeparators(t.stingerPath));
	stingerPoint->setValue(t.stingerPointMs);
	TransitionChanged();
}

CanvasTransition CanvasDialog::Transition() const
{
	CanvasTransition t;
	t.type = (CanvasTransition::Type)transition->currentData().toInt();
	t.fadeMs = fadeMs->value();
	t.stingerPath = QDir::fromNativeSeparators(stingerPath->text().trimmed());
	t.stingerPointMs = stingerPoint->value();
	return t;
}

void CanvasDialog::accept()
{
	if (nameEdit->text().trimmed().isEmpty()) {
		QMessageBox::warning(this, windowTitle(), T("Error.NameRequired"));
		return;
	}
	const CanvasTransition t = Transition();
	if (t.type == CanvasTransition::Stinger && !QFileInfo(t.stingerPath).isFile()) {
		QMessageBox::warning(this, windowTitle(), T("Canvas.StingerMissing"));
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
