/*
DragonCast - multistreaming plugin for OBS Studio
Copyright (C) 2026 RedDragonNode

This program is free software; you can redistribute it and/or modify
it under the terms of the GNU General Public License as published by
the Free Software Foundation; either version 2 of the License, or
(at your option) any later version.
*/

#include "settings-dialog.hpp"
#include "ask.hpp"
#include "sleepychat-page.hpp"
#include "profile-bar.hpp"
#include "multistream-dock.hpp"
#include "canvas-dialog.hpp"
#include "canvas-manager.hpp"
#include "dragondock-client.hpp"
#include "streamerbot-page.hpp"
#include "obs-stream.hpp"
#include <plugin-support.h>

#include <obs-module.h>
#include <util/config-file.h>
#include <obs-frontend-api.h>
#include <QEvent>
#include <QIcon>
#include <QAction>
#include <QTimer>
#include <QApplication>

#include <QCheckBox>
#include <QColorDialog>
#include <QComboBox>
#include <QSignalBlocker>
#include <QSpinBox>
#include <QInputDialog>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QGuiApplication>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QListWidget>
#include <QMessageBox>
#include <QPushButton>
#include <QScreen>
#include <QStackedWidget>
#include <QVBoxLayout>

#include <algorithm>

static QString T(const char *key)
{
	return QString::fromUtf8(obs_module_text(key));
}

static QString Sep()
{
	return QStringLiteral(" ") + QChar(0x00B7) + QStringLiteral(" ");
}

static QLabel *PageTitle(const QString &text, QWidget *parent)
{
	auto *label = new QLabel(text, parent);
	QFont f = label->font();
	f.setBold(true);
	f.setPointSizeF(f.pointSizeF() * 1.25);
	label->setFont(f);
	return label;
}

SettingsDialog::SettingsDialog(MultistreamDock *d, QWidget *parent) : QDialog(parent), dock(d)
{
	setWindowTitle(T("Settings.Title"));
	setAttribute(Qt::WA_DeleteOnClose);
	resize(1082, 960);

	auto *layout = new QVBoxLayout(this);
	auto *body = new QHBoxLayout();

	nav = new QListWidget(this);
	/* Shown order; each entry carries its page number (0 = streams, 1 =
	 * recordings, 2 = canvases, 3 = design, 4 = layouts, 5 = Streamer.bot,
	 * 6 = SleepyChat) */
	const struct {
		const char *title;
		int page;
	} entries[] = {{"Settings.Design", 3},    {"Settings.Streams", 0}, {"Settings.Recordings", 1},
		       {"Settings.Canvases", 2},  {"Settings.Layouts", 4}, {"Settings.StreamerBot", 5},
		       {"Settings.SleepyChat", 6}};
	for (const auto &e : entries) {
		auto *item = new QListWidgetItem(T(e.title), nav);
		item->setData(Qt::UserRole, e.page);
	}
	nav->setFixedWidth(170);
	QFont navFont = nav->font();
	navFont.setPointSizeF(navFont.pointSizeF() * 1.1);
	nav->setFont(navFont);
	nav->setSpacing(3);

	auto *stack = new QStackedWidget(this);
	stack->addWidget(CreateTargetsPage(0));
	stack->addWidget(CreateTargetsPage(1));
	stack->addWidget(CreateCanvasPage());
	stack->addWidget(CreateDesignPage());
	stack->addWidget(CreateLayoutsPage());
	stack->addWidget(CreateStreamerBotPage(this, PageTitle(QStringLiteral("Streamer.bot"), this)));
	stack->addWidget(CreateSleepyChatPage(this, PageTitle(T("Settings.SleepyChat"), this)));

	body->addWidget(nav);
	body->addWidget(stack, 1);
	layout->addLayout(body, 1);

	auto *buttons = new QDialogButtonBox(QDialogButtonBox::Close, this);
	layout->addWidget(buttons);

	/* Copyright and licence, as GPL v2 section 2c asks of interactive programs */
	auto *copyright = new QLabel(T("Footer.Copyright").arg(QString::fromUtf8(PLUGIN_VERSION)), this);
	copyright->setEnabled(false);
	copyright->setAlignment(Qt::AlignCenter);
	layout->addWidget(copyright);
	connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::close);

	connect(nav, &QListWidget::currentRowChanged, this, [this, stack](int row) {
		const int page = row >= 0 ? nav->item(row)->data(Qt::UserRole).toInt() : 0;
		stack->setCurrentIndex(page);
	});
	ShowPage(0);

	connect(dock, &MultistreamDock::TargetsChanged, this, qOverload<>(&SettingsDialog::RefreshTargets));
	connect(CanvasManager::Instance(), &CanvasManager::CanvasesChanged, this, [this]() {
		RefreshCanvases();
		RefreshTargets();
	});

	RefreshTargets();
	RefreshCanvases();
}

void SettingsDialog::ShowPage(int page)
{
	for (int row = 0; row < nav->count(); row++)
		if (nav->item(row)->data(Qt::UserRole).toInt() == page)
			nav->setCurrentRow(row);
}

void SettingsDialog::showEvent(QShowEvent *event)
{
	QDialog::showEvent(event);
	if (centered)
		return;
	centered = true;

	QScreen *screen = parentWidget() ? parentWidget()->screen() : QGuiApplication::primaryScreen();
	if (!screen)
		return;
	/* Smaller screens: fit the default size in */
	const QRect avail = screen->availableGeometry();
	const QSize frame = frameGeometry().size() - size();
	resize(std::min(width(), avail.width() - frame.width()), std::min(height(), avail.height() - frame.height()));
	QRect g = frameGeometry();
	g.moveCenter(avail.center());
	move(g.topLeft());
}

/* ------------------------------------------------------------------------- */

QString SettingsDialog::KindId(int kind)
{
	return kind == 1 ? QStringLiteral("record") : QStringLiteral("stream");
}

QWidget *SettingsDialog::CreateTargetsPage(int kind)
{
	auto *page = new QWidget(this);
	auto *layout = new QVBoxLayout(page);
	layout->setContentsMargins(8, 0, 0, 0);
	layout->addWidget(PageTitle(T(kind == 1 ? "Settings.Recordings" : "Settings.Streams"), page));
	layout->addWidget(CreateProfileBar(page));

	auto *hint = new QLabel(T(kind == 1 ? "Settings.RecordingsHint" : "Settings.StreamsHint"), page);
	hint->setWordWrap(true);
	layout->addWidget(hint);

	if (kind == 0) {
		auto *modeBox = new QGroupBox(T("StartMode.Title"), page);
		auto *modeLayout = new QVBoxLayout(modeBox);
		auto *modeRow = new QHBoxLayout();
		startMode = new QComboBox(modeBox);
		startMode->addItem(T("StartMode.Together"));
		startMode->addItem(T("StartMode.Staggered"));
		modeRow->addWidget(startMode);
		startDelayRow = new QWidget(modeBox);
		auto *delayLayout = new QHBoxLayout(startDelayRow);
		delayLayout->setContentsMargins(8, 0, 0, 0);
		startDelay = new QSpinBox(startDelayRow);
		startDelay->setRange(1, 60);
		startDelay->setSuffix(QStringLiteral(" s"));
		delayLayout->addWidget(new QLabel(T("StartMode.Delay"), startDelayRow));
		delayLayout->addWidget(startDelay);
		modeRow->addWidget(startDelayRow);
		modeRow->addStretch(1);
		modeLayout->addLayout(modeRow);
		auto *modeInfo = new QLabel(T("StartMode.Info"), modeBox);
		modeInfo->setWordWrap(true);
		modeInfo->setStyleSheet(QStringLiteral("color:#999"));
		modeLayout->addWidget(modeInfo);
		layout->addWidget(modeBox);
		UpdateStartMode();
		auto apply = [this]() {
			dock->SetStartMode(startMode->currentIndex() == 1, startDelay->value());
			startDelayRow->setVisible(startMode->currentIndex() == 1);
		};
		connect(startMode, &QComboBox::currentIndexChanged, this, apply);
		connect(startDelay, &QSpinBox::valueChanged, this, apply);
	}

	if (kind == 0) {
		/* Signed in through OBS (Settings → Stream → connect account): that
		 * stream belongs to OBS, a click leads there */
		/* Icon and two lines of text, the whole frame clickable */
		obsStream = new QPushButton(page);
		obsStream->setObjectName(QStringLiteral("dragoncastObsStream"));
		obsStream->setCursor(Qt::PointingHandCursor);
		obsStream->setStyleSheet(
			QStringLiteral("QPushButton#dragoncastObsStream { text-align: left; padding: 0px;"
				       " border: 1px solid rgba(255,255,255,0.18); border-radius: 4px; }"));
		auto *rowLayout = new QHBoxLayout(obsStream);
		rowLayout->setContentsMargins(10, 6, 10, 6);
		auto *icon = new QLabel(obsStream);
		icon->setPixmap(QIcon(QStringLiteral(":/res/images/obs.png")).pixmap(28, 28));
		icon->setAttribute(Qt::WA_TransparentForMouseEvents);
		auto *texts = new QVBoxLayout();
		texts->setSpacing(1);
		obsStreamTitle = new QLabel(obsStream);
		QFont bold = obsStreamTitle->font();
		bold.setBold(true);
		obsStreamTitle->setFont(bold);
		obsStreamInfo = new QLabel(obsStream);
		for (QLabel *l : {obsStreamTitle, obsStreamInfo}) {
			l->setAttribute(Qt::WA_TransparentForMouseEvents);
			texts->addWidget(l);
		}
		rowLayout->addWidget(icon);
		rowLayout->addLayout(texts, 1);
		layout->addWidget(obsStream);
		layout->addSpacing(4);
		connect(obsStream, &QPushButton::clicked, this, [this]() {
			QMessageBox::information(this, T("ObsStream.Title"),
						 T("ObsStream.Info")
							 .replace(QStringLiteral("\\n"), QStringLiteral("\n"))
							 .arg(obsStream->property("service").toString(),
							      obsStream->property("account").toString()));
			OpenObsStreamSettings();
		});
		UpdateObsStream();
	}

	auto *row = new QHBoxLayout();
	QListWidget *list = targetList[kind] = new QListWidget(page);
	list->setSpacing(2);
	row->addWidget(list, 1);

	auto *buttons = new QVBoxLayout();
	auto *add = new QPushButton(T(kind == 1 ? "AddRecording" : "AddStream"), page);
	targetEdit[kind] = new QPushButton(T("Edit"), page);
	targetDuplicate[kind] = new QPushButton(T("Duplicate"), page);
	targetDelete[kind] = new QPushButton(T("Delete"), page);
	targetUp[kind] = new QPushButton(T("Canvas.MoveUp"), page);
	targetDown[kind] = new QPushButton(T("Canvas.MoveDown"), page);
	buttons->addWidget(add);
	buttons->addWidget(targetEdit[kind]);
	buttons->addWidget(targetDuplicate[kind]);
	buttons->addWidget(targetDelete[kind]);
	buttons->addSpacing(12);
	buttons->addWidget(targetUp[kind]);
	buttons->addWidget(targetDown[kind]);
	buttons->addStretch(1);
	row->addLayout(buttons);
	layout->addLayout(row, 1);

	auto *activeHint = new QLabel(T("Settings.ActiveHint"), page);
	activeHint->setWordWrap(true);
	layout->addWidget(activeHint);

	connect(add, &QPushButton::clicked, this, [this, kind]() { dock->AddTarget(KindId(kind), this); });
	auto edit = [this, kind]() {
		if (StreamTarget *t = SelectedTarget(kind))
			dock->EditTarget(t, this);
	};
	connect(targetEdit[kind], &QPushButton::clicked, this, edit);
	connect(list, &QListWidget::itemDoubleClicked, this, edit);
	connect(targetDuplicate[kind], &QPushButton::clicked, this, [this, kind]() {
		if (StreamTarget *t = SelectedTarget(kind))
			dock->DuplicateTarget(t);
	});
	connect(targetDelete[kind], &QPushButton::clicked, this, [this, kind]() {
		if (StreamTarget *t = SelectedTarget(kind))
			dock->DeleteTarget(t, this);
	});
	connect(targetUp[kind], &QPushButton::clicked, this, [this, kind]() {
		if (StreamTarget *t = SelectedTarget(kind))
			dock->MoveTarget(t, -1);
	});
	connect(targetDown[kind], &QPushButton::clicked, this, [this, kind]() {
		if (StreamTarget *t = SelectedTarget(kind))
			dock->MoveTarget(t, 1);
	});
	connect(list, &QListWidget::currentRowChanged, this, [this, kind]() { UpdateTargetButtons(kind); });

	return page;
}

StreamTarget *SettingsDialog::SelectedTarget(int kind) const
{
	const int row = targetList[kind]->currentRow();
	const QList<StreamTarget *> targets = dock->Targets(KindId(kind));
	return row >= 0 && row < targets.size() ? targets[row] : nullptr;
}

void SettingsDialog::UpdateObsStream()
{
	if (!obsStream)
		return;
	const ObsStreamInfo info = ReadObsStream();
	obsStream->setVisible(info.signedIn);
	if (!info.signedIn)
		return;
	obsStreamTitle->setText(T("ObsStream.RowTitle").arg(info.service));
	/* One line each, like the dock */
	obsStreamInfo->setText(ObsStreamLines(info, true).join(QStringLiteral("\n")));
	obsStream->setToolTip(T("ObsStream.Tip"));
	/* As high as its lines: a push button does not grow by itself */
	const QMargins m = obsStream->layout()->contentsMargins();
	const int infoLines = std::max(1, (int)obsStreamInfo->text().count(QLatin1Char('\n')) + 1);
	const int textHeight =
		obsStreamTitle->fontMetrics().height() + obsStreamInfo->fontMetrics().lineSpacing() * infoLines + 4;
	obsStream->setFixedHeight(std::max(textHeight, 28) + m.top() + m.bottom() + 6);
	obsStream->setProperty("service", info.service);
	obsStream->setProperty("account", info.account.isEmpty() ? info.service : info.account);
}

void SettingsDialog::changeEvent(QEvent *event)
{
	QDialog::changeEvent(event);
	if (event->type() == QEvent::ActivationChange && isActiveWindow())
		UpdateObsStream();
}

void SettingsDialog::RefreshTargets()
{
	UpdateObsStream();
	RefreshTargets(0);
	RefreshTargets(1);
	UpdateStartMode();
}

/* Shows the start mode of the current profile */
void SettingsDialog::UpdateStartMode()
{
	if (!startMode)
		return;
	const QSignalBlocker blockMode(startMode);
	const QSignalBlocker blockDelay(startDelay);
	startMode->setCurrentIndex(dock->StaggeredStart() ? 1 : 0);
	startDelay->setValue(dock->StartDelay());
	startDelayRow->setVisible(dock->StaggeredStart());
}

void SettingsDialog::RefreshTargets(int kind)
{
	QListWidget *list = targetList[kind];
	/* By id, not by row: after a move the row holds the neighbour */
	const QString selectedId = list->currentItem() ? list->currentItem()->data(Qt::UserRole).toString() : QString();
	const QList<StreamTarget *> targets = dock->Targets(KindId(kind));

	list->clear();
	int selectRow = targets.isEmpty() ? -1 : 0;
	for (int i = 0; i < targets.size(); i++) {
		StreamTarget *target = targets[i];
		const TargetConfig &cfg = target->Config();

		/* One line each, under the name; a stream's service is in its tooltip */
		QStringList lines;
		if (cfg.IsRecord())
			lines << cfg.FormatName();
		if (!cfg.canvasUuid.isEmpty()) {
			const QString canvasName = CanvasManager::Instance()->CanvasName(cfg.canvasUuid);
			lines << T("Canvas.Short").arg(canvasName.isEmpty() ? T("Canvas.Missing") : canvasName);
		}
		lines << (cfg.customEncoder ? T("Encoder.CustomShort") : T("Encoder.SharedShort"));
		if (cfg.autoStart)
			lines << T(cfg.IsRecord() ? "AutoRecordShort" : "AutoStartShort");
		if (target->IsActive())
			lines << T(cfg.IsRecord() ? "Status.Recording" : "Status.Live");

		auto *item =
			new QListWidgetItem(cfg.name + QStringLiteral("\n") + lines.join(QStringLiteral("\n")), list);
		item->setToolTip(cfg.IsRecord() ? cfg.recordPath
						: cfg.ServiceName() + QStringLiteral("\n") + cfg.ServerUrl());
		item->setData(Qt::UserRole, cfg.id);
		if (cfg.id == selectedId)
			selectRow = i;

		/* Keep the buttons in step with start and stop from the dock */
		connect(target, &StreamTarget::StateChanged, this, qOverload<>(&SettingsDialog::UpdateTargetButtons),
			Qt::UniqueConnection);
	}
	list->setCurrentRow(selectRow);
	UpdateTargetButtons(kind);
}

void SettingsDialog::UpdateTargetButtons()
{
	UpdateTargetButtons(0);
	UpdateTargetButtons(1);
}

void SettingsDialog::UpdateTargetButtons(int kind)
{
	StreamTarget *t = SelectedTarget(kind);
	const int row = targetList[kind]->currentRow();
	const bool editable = t && !t->IsActive();
	targetEdit[kind]->setEnabled(editable);
	targetDelete[kind]->setEnabled(editable);
	targetDuplicate[kind]->setEnabled(t != nullptr);
	targetUp[kind]->setEnabled(t && row > 0);
	targetDown[kind]->setEnabled(t && row < targetList[kind]->count() - 1);
}

/* ------------------------------------------------------------------------- */

QWidget *SettingsDialog::CreateCanvasPage()
{
	auto *page = new QWidget(this);
	auto *layout = new QVBoxLayout(page);
	layout->setContentsMargins(8, 0, 0, 0);
	layout->addWidget(PageTitle(T("Settings.Canvases"), page));

	auto *hint = new QLabel(T("Settings.CanvasHint"), page);
	hint->setWordWrap(true);
	layout->addWidget(hint);

	auto *row = new QHBoxLayout();
	canvasList = new QListWidget(page);
	canvasList->setSpacing(2);
	row->addWidget(canvasList, 1);

	auto *buttons = new QVBoxLayout();
	auto *add = new QPushButton(T("Canvas.Add"), page);
	canvasEdit = new QPushButton(T("Edit"), page);
	canvasDelete = new QPushButton(T("Delete"), page);
	canvasShow = new QPushButton(T("Settings.ShowDock"), page);
	canvasUp = new QPushButton(T("Canvas.MoveUp"), page);
	canvasDown = new QPushButton(T("Canvas.MoveDown"), page);
	buttons->addWidget(add);
	buttons->addWidget(canvasEdit);
	buttons->addWidget(canvasDelete);
	buttons->addSpacing(12);
	buttons->addWidget(canvasUp);
	buttons->addWidget(canvasDown);
	buttons->addSpacing(12);
	buttons->addWidget(canvasShow);
	buttons->addStretch(1);
	row->addLayout(buttons);
	layout->addLayout(row, 1);

	connect(add, &QPushButton::clicked, this, &SettingsDialog::AddCanvas);
	connect(canvasEdit, &QPushButton::clicked, this, &SettingsDialog::EditCanvas);
	connect(canvasList, &QListWidget::itemDoubleClicked, this, &SettingsDialog::EditCanvas);
	connect(canvasDelete, &QPushButton::clicked, this, &SettingsDialog::DeleteCanvas);
	connect(canvasShow, &QPushButton::clicked, this, [this]() {
		const QString uuid = SelectedCanvas();
		if (!uuid.isEmpty())
			emit CanvasManager::Instance() -> ShowDockRequested(uuid);
	});
	connect(canvasList, &QListWidget::currentRowChanged, this, &SettingsDialog::UpdateCanvasButtons);
	/* Own order; the selection follows the moved canvas (by uuid) */
	connect(canvasUp, &QPushButton::clicked, this,
		[this]() { CanvasManager::Instance()->MoveCanvas(SelectedCanvas(), -1); });
	connect(canvasDown, &QPushButton::clicked, this,
		[this]() { CanvasManager::Instance()->MoveCanvas(SelectedCanvas(), 1); });

	return page;
}

QString SettingsDialog::SelectedCanvas() const
{
	QListWidgetItem *item = canvasList->currentItem();
	return item ? item->data(Qt::UserRole).toString() : QString();
}

void SettingsDialog::RefreshCanvases()
{
	const QString selected = SelectedCanvas();
	canvasList->clear();

	int selectRow = -1;
	const QList<CanvasInfo> canvases = CanvasManager::Instance()->Canvases();
	for (int i = 0; i < canvases.size(); i++) {
		const CanvasInfo &info = canvases[i];
		QString fps;
		if (info.fpsNum <= 0 || info.fpsDen <= 0)
			fps = T("Canvas.FpsMain");
		else if (info.fpsNum % info.fpsDen == 0)
			fps = QString::number(info.fpsNum / info.fpsDen) + QStringLiteral(" FPS");
		else
			fps = QString::number((double)info.fpsNum / info.fpsDen, 'f', 2) + QStringLiteral(" FPS");

		auto *item = new QListWidgetItem(CanvasManager::Instance()->CanvasName(info.uuid) +
							 QStringLiteral("\n%1x%2").arg(info.width).arg(info.height) +
							 Sep() + fps,
						 canvasList);
		item->setData(Qt::UserRole, info.uuid);
		if (info.uuid == selected || selectRow < 0)
			selectRow = i;
	}
	canvasList->setCurrentRow(selectRow);
	UpdateCanvasButtons();
}

void SettingsDialog::UpdateCanvasButtons()
{
	const bool has = !SelectedCanvas().isEmpty();
	canvasEdit->setEnabled(has);
	canvasDelete->setEnabled(has);
	canvasShow->setEnabled(has);
	const int row = canvasList->currentRow();
	canvasUp->setEnabled(has && row > 0);
	canvasDown->setEnabled(has && row < canvasList->count() - 1);
}

void SettingsDialog::AddCanvas()
{
	CanvasDialog dialog(T("Canvas.DefaultName"), 1080, 1920, 0, 0, true, this);
	if (dialog.exec() != QDialog::Accepted)
		return;
	const QString uuid = CanvasManager::Instance()->CreateCanvas(dialog.Name(), dialog.Width(), dialog.Height(),
								     dialog.FpsNum(), dialog.FpsDen());
	if (!uuid.isEmpty())
		CanvasManager::Instance()->SetTransition(uuid, dialog.Transition());
	else
		QMessageBox::warning(this, T("Canvas.TitleAdd"), T("Canvas.CreateFailed"));
}

void SettingsDialog::EditCanvas()
{
	const QString uuid = SelectedCanvas();
	const CanvasInfo *info = CanvasManager::Instance()->Find(uuid);
	if (!info)
		return;
	CanvasDialog dialog(CanvasManager::Instance()->CanvasName(uuid), info->width, info->height, info->fpsNum,
			    info->fpsDen, false, this);
	dialog.SetTransition(info->transition);
	if (dialog.exec() != QDialog::Accepted)
		return;
	if (!CanvasManager::Instance()->UpdateCanvas(uuid, dialog.Name(), dialog.Width(), dialog.Height(),
						     dialog.FpsNum(), dialog.FpsDen()))
		QMessageBox::warning(this, T("Canvas.TitleEdit"), T("Canvas.CreateFailed"));
	CanvasManager::Instance()->SetTransition(uuid, dialog.Transition());
}

void SettingsDialog::DeleteCanvas()
{
	const QString uuid = SelectedCanvas();
	if (uuid.isEmpty())
		return;
	const QString name = CanvasManager::Instance()->CanvasName(uuid);
	if (!AskYesNo(this, T("Canvas.DeleteTitle"), T("Canvas.DeleteText").arg(name)))
		return;
	CanvasManager::Instance()->RemoveCanvas(uuid);
}

/* ------------------------------------------------------------------------- */

QWidget *SettingsDialog::CreateDesignPage()
{
	auto *page = new QWidget(this);
	auto *layout = new QVBoxLayout(page);
	layout->setContentsMargins(8, 0, 0, 0);
	layout->addWidget(PageTitle(T("Settings.Design"), page));

	/* The RedDragon theme and its colours belong to DragonDock now */
	auto *hint = new QLabel(T(DragonDockLoaded() ? "Design.MovedHint" : "Design.MissingHint"), page);
	hint->setWordWrap(true);
	layout->addWidget(hint);
	auto *open = new QPushButton(T("Layouts.OpenDragonDock"), page);
	open->setEnabled(DragonDockLoaded());
	layout->addWidget(open, 0, Qt::AlignLeft);
	layout->addStretch(1);
	connect(open, &QPushButton::clicked, this, []() { DragonDockOpenSettings("design"); });
	return page;
}

QWidget *SettingsDialog::CreateLayoutsPage()
{
	auto *page = new QWidget(this);
	auto *layout = new QVBoxLayout(page);
	layout->setContentsMargins(8, 0, 0, 0);
	layout->addWidget(PageTitle(T("Settings.Layouts"), page));

	/* Layouts, the layout bar and snap layouts are DragonDock's now */
	auto *hint = new QLabel(T(DragonDockLoaded() ? "Layouts.MovedHint" : "Layouts.MissingHint"), page);
	hint->setWordWrap(true);
	hint->setTextFormat(Qt::RichText);
	hint->setOpenExternalLinks(true);
	layout->addWidget(hint);
	auto *open = new QPushButton(T("Layouts.OpenDragonDock"), page);
	open->setEnabled(DragonDockLoaded());
	layout->addWidget(open, 0, Qt::AlignLeft);
	layout->addStretch(1);
	connect(open, &QPushButton::clicked, this, []() { DragonDockOpenSettings("layouts"); });
	return page;
}
