/*
DragonCast - multistreaming plugin for OBS Studio
Copyright (C) 2026 RedDragonNode

This program is free software; you can redistribute it and/or modify
it under the terms of the GNU General Public License as published by
the Free Software Foundation; either version 2 of the License, or
(at your option) any later version.
*/

#include "multistream-dock.hpp"
#include "ask.hpp"
#include "obs-stream.hpp"
#include "target-dialog.hpp"
#include "settings-dialog.hpp"
#include "canvas-manager.hpp"

#include <obs-module.h>
#include <obs-frontend-api.h>
#include <plugin-support.h>
#include <util/platform.h>

#include <QDateTime>
#include <QHBoxLayout>
#include <QLabel>
#include <QLocale>
#include <QMenu>
#include <QToolButton>
#include <QMessageBox>
#include <QPushButton>
#include <QScrollArea>
#include <QTimer>

#include <algorithm>
#include <QUuid>
#include <QVBoxLayout>

static QString T(const char *key)
{
	return QString::fromUtf8(obs_module_text(key));
}

/* "Dropped Frames (Network)" as in OBS' statistics, with its limits for the colours */
static QString DroppedLine(int dropped, int total)
{
	const double percent = total > 0 ? dropped * 100.0 / total : 0.0;
	const QLocale locale;
	const QString text =
		T("DroppedFrames")
			.arg(locale.toString(dropped), locale.toString(total), locale.toString(percent, 'f', 1))
			.toHtmlEscaped();
	if (percent <= 1.0)
		return text;
	return QStringLiteral("<span style=\"color: %1;\">%2</span>")
		.arg(percent > 5.0 ? QStringLiteral("#e05050") : QStringLiteral("#e0a000"), text);
}

/* One line each; the dropped frames (ready-made, may be empty) come after the status */
static void SetStatusLines(QLabel *label, QStringList lines, const QString &dropped)
{
	for (QString &line : lines)
		line = line.toHtmlEscaped().replace(QLatin1Char('\n'), QStringLiteral("<br>"));
	if (!dropped.isEmpty())
		lines.insert(1, dropped);
	label->setText(lines.join(QStringLiteral("<br>")));
}

/* ------------------------------------------------------------------------- */

TargetRow::TargetRow(StreamTarget *t, QWidget *parent) : QFrame(parent), target(t)
{
	setFrameShape(QFrame::StyledPanel);

	auto *layout = new QVBoxLayout(this);
	layout->setContentsMargins(6, 4, 6, 4);
	layout->setSpacing(2);

	auto *top = new QHBoxLayout();
	dot = new QLabel(this);
	dot->setFixedSize(10, 10);
	nameLabel = new QLabel(this);
	QFont f = nameLabel->font();
	f.setBold(true);
	nameLabel->setFont(f);
	nameLabel->setTextInteractionFlags(Qt::NoTextInteraction);

	startStop = new QPushButton(this);

	top->addWidget(dot);
	top->addWidget(nameLabel, 1);
	top->addWidget(startStop);
	layout->addLayout(top);

	statusLabel = new QLabel(this);
	statusLabel->setTextFormat(Qt::RichText);
	statusLabel->setWordWrap(true);
	layout->addWidget(statusLabel);

	connect(startStop, &QPushButton::clicked, this, [this]() {
		if (target->IsActive())
			target->Stop();
		else
			target->Start();
	});
	connect(target, &StreamTarget::StateChanged, this, &TargetRow::Refresh);

	Refresh();
}

void TargetRow::Refresh()
{
	const TargetConfig &cfg = target->Config();
	nameLabel->setText(cfg.name);
	nameLabel->setToolTip(cfg.IsRecord() ? cfg.recordPath
					     : cfg.ServiceName() + QStringLiteral("\n") + cfg.ServerUrl());

	QString color;
	QString status;
	switch (target->State()) {
	case TargetState::Stopped:
		color = QStringLiteral("#808080");
		status = T("Status.Stopped");
		break;
	case TargetState::Starting:
		color = QStringLiteral("#e0a000");
		status = T("Status.Starting");
		break;
	case TargetState::Live:
		color = QStringLiteral("#20b030");
		status = T(cfg.IsRecord() ? "Status.Recording" : "Status.Live");
		if (kbps > 0)
			status += (QStringLiteral(" ") + QChar(0x2013) + QStringLiteral(" ")) + T("Rate").arg(kbps);
		break;
	case TargetState::Reconnecting:
		color = QStringLiteral("#e0a000");
		status = T("Status.Reconnecting");
		break;
	case TargetState::Stopping:
		color = QStringLiteral("#e0a000");
		status = T("Status.Stopping");
		break;
	case TargetState::Error:
		color = QStringLiteral("#d03030");
		status = T("Status.Error") + QStringLiteral(": ") + target->LastError();
		break;
	}

	/* One line each, under the status; a stream's service is in the name's tooltip */
	QStringList lines{status};
	if (cfg.IsRecord())
		lines << cfg.FormatName();
	if (!cfg.canvasUuid.isEmpty()) {
		const QString canvasName = CanvasManager::Instance()->CanvasName(cfg.canvasUuid);
		lines << T("Canvas.Short").arg(canvasName.isEmpty() ? T("Canvas.Missing") : canvasName);
	}
	lines << (cfg.customEncoder ? T("Encoder.CustomShort") : T("Encoder.SharedShort"));
	if (cfg.autoStart)
		lines << T(cfg.IsRecord() ? "AutoRecordShort" : "AutoStartShort");

	dot->setStyleSheet(QStringLiteral("background-color: %1; border-radius: 5px;").arg(color));
	const bool sending = !cfg.IsRecord() &&
			     (target->State() == TargetState::Live || target->State() == TargetState::Reconnecting);
	SetStatusLines(statusLabel, lines,
		       sending ? DroppedLine(target->DroppedFrames(), target->TotalFrames()) : QString());
	statusLabel->setToolTip(sending ? T("DroppedFrames.Tip") : target->LastError());

	const bool active = target->IsActive();
	startStop->setText(active ? T("Stop") : T("Start"));
	startStop->setEnabled(target->State() != TargetState::Stopping);

	if (!active) {
		kbps = 0;
		lastBytes = 0;
		lastTime = 0;
	}
}

void TargetRow::UpdateBitrate()
{
	if (target->State() != TargetState::Live) {
		return;
	}

	const uint64_t bytes = target->TotalBytes();
	const qint64 now = QDateTime::currentMSecsSinceEpoch();
	if (lastTime > 0 && now > lastTime && bytes >= lastBytes)
		kbps = (int)((bytes - lastBytes) * 8 / (uint64_t)(now - lastTime));
	lastBytes = bytes;
	lastTime = now;
	Refresh();
}

/* ------------------------------------------------------------------------- */

/* OBS' own stream, shown like the other streams when OBS itself is signed in
 * to a platform; started and stopped like OBS' "Start Streaming" */
class ObsStreamRow : public QFrame {
public:
	explicit ObsStreamRow(QWidget *parent) : QFrame(parent)
	{
		setFrameShape(QFrame::StyledPanel);
		auto *layout = new QVBoxLayout(this);
		layout->setContentsMargins(6, 4, 6, 4);
		layout->setSpacing(2);
		auto *top = new QHBoxLayout();
		dot = new QLabel(this);
		dot->setFixedSize(10, 10);
		nameLabel = new QLabel(this);
		QFont f = nameLabel->font();
		f.setBold(true);
		nameLabel->setFont(f);
		startStop = new QPushButton(this);
		top->addWidget(dot);
		top->addWidget(nameLabel, 1);
		top->addWidget(startStop);
		layout->addLayout(top);
		statusLabel = new QLabel(this);
		statusLabel->setTextFormat(Qt::RichText);
		statusLabel->setWordWrap(true);
		layout->addWidget(statusLabel);
		connect(startStop, &QPushButton::clicked, this, []() {
			if (ObsStreamActive())
				StopObsStream();
			else
				StartObsStream();
		});
		Update();
	}

	/* Once a second: sign-in, state and data rate */
	void Update()
	{
		const ObsStreamInfo info = ReadObsStream();
		setVisible(info.signedIn);
		if (!info.signedIn)
			return;
		nameLabel->setText(T("ObsStream.DockName").arg(info.service));
		setToolTip(T("ObsStream.DockTip"));

		/* Before OBS has finished loading it has no stream output yet */
		obs_output_t *output = ObsStreamReady() ? obs_frontend_get_streaming_output() : nullptr;
		const bool active = output && obs_output_active(output);
		const bool reconnecting = output && obs_output_reconnecting(output);
		QString color = QStringLiteral("#808080");
		QString status = T("Status.Stopped");
		QString dropped;
		if (active || reconnecting)
			dropped =
				DroppedLine(obs_output_get_frames_dropped(output), obs_output_get_total_frames(output));
		if (reconnecting) {
			color = QStringLiteral("#e0a000");
			status = T("Status.Reconnecting");
		} else if (active) {
			color = QStringLiteral("#20b030");
			status = T("Status.Live");
			const uint64_t bytes = obs_output_get_total_bytes(output);
			const qint64 now = QDateTime::currentMSecsSinceEpoch();
			if (lastTime > 0 && now > lastTime && bytes >= lastBytes)
				kbps = (int)((bytes - lastBytes) * 8 / (uint64_t)(now - lastTime));
			lastBytes = bytes;
			lastTime = now;
			if (kbps > 0)
				status += (QStringLiteral(" ") + QChar(0x2013) + QStringLiteral(" ")) +
					  T("Rate").arg(kbps);
		} else {
			kbps = 0;
			lastBytes = 0;
			lastTime = 0;
		}
		obs_output_release(output);

		dot->setStyleSheet(QStringLiteral("background-color: %1; border-radius: 5px;").arg(color));
		QStringList lines = ObsStreamLines(info, false);
		lines.prepend(status);
		SetStatusLines(statusLabel, lines, dropped);
		statusLabel->setToolTip(dropped.isEmpty() ? QString() : T("DroppedFrames.Tip"));
		startStop->setText(active ? T("Stop") : T("Start"));
	}

private:
	QLabel *dot;
	QLabel *nameLabel;
	QLabel *statusLabel;
	QPushButton *startStop;
	uint64_t lastBytes = 0;
	qint64 lastTime = 0;
	int kbps = 0;
};

/* ------------------------------------------------------------------------- */

MultistreamDock::MultistreamDock(QWidget *parent) : QWidget(parent)
{
	auto *layout = new QVBoxLayout(this);
	layout->setContentsMargins(4, 4, 4, 4);

	auto *buttons = new QHBoxLayout();
	auto *startAll = new QPushButton(T("StartAll"), this);
	auto *stopAll = new QPushButton(T("StopAll"), this);
	auto *settingsButton = new QToolButton(this);
	settingsButton->setText(QString(QChar(0x2699)));
	settingsButton->setToolTip(T("Settings.Title"));
	settingsButton->setAutoRaise(true);
	buttons->addWidget(startAll);
	buttons->addWidget(stopAll);
	buttons->addStretch(1);
	buttons->addWidget(settingsButton);
	layout->addLayout(buttons);

	auto *scroll = new QScrollArea(this);
	scroll->setWidgetResizable(true);
	scroll->setFrameShape(QFrame::NoFrame);
	auto *listWidget = new QWidget(scroll);
	auto *listLayout = new QVBoxLayout(listWidget);
	listLayout->setContentsMargins(0, 0, 0, 0);

	/* Two sections: streams (platforms) and recordings (files) */
	auto section = [listWidget, listLayout](const char *title, const char *empty, QVBoxLayout *&rowsLayout,
						QLabel *&hint) {
		auto *header = new QLabel(T(title), listWidget);
		header->setObjectName(QStringLiteral("dragoncastSectionTitle"));
		QFont f = header->font();
		f.setBold(true);
		header->setFont(f);
		listLayout->addWidget(header);
		rowsLayout = new QVBoxLayout();
		rowsLayout->setContentsMargins(0, 0, 0, 0);
		listLayout->addLayout(rowsLayout);
		hint = new QLabel(T(empty), listWidget);
		hint->setWordWrap(true);
		hint->setProperty("class", QStringLiteral("text-muted"));
		listLayout->addWidget(hint);
	};
	section("Section.Streams", "NoStreams", streamLayout, streamHint);
	obsRow = new ObsStreamRow(listWidget);
	streamLayout->addWidget(obsRow);
	listLayout->addSpacing(8);
	section("Section.Recordings", "NoRecordings", recordLayout, recordHint);
	listLayout->addStretch(1);
	scroll->setWidget(listWidget);
	layout->addWidget(scroll, 1);

	connect(settingsButton, &QToolButton::clicked, this, [this]() { OpenSettings(); });
	connect(startAll, &QPushButton::clicked, this, [this]() { StartAll(); });
	connect(stopAll, &QPushButton::clicked, this, [this]() { StopAll(); });

	bitrateTimer = new QTimer(this);
	bitrateTimer->setInterval(1000);
	connect(bitrateTimer, &QTimer::timeout, this, [this]() {
		for (TargetRow *row : rows)
			row->UpdateBitrate();
		obsRow->Update();
	});
	bitrateTimer->start();

	LoadTargets();

	connect(CanvasManager::Instance(), &CanvasManager::CanvasAboutToChange, this, [this](const QString &uuid) {
		StopCanvasTargets(uuid);
		obs_canvas_t *canvas = CanvasManager::Instance()->GetCanvas(uuid);
		LeaveCanvas(canvas);
		obs_canvas_release(canvas);
	});
	connect(CanvasManager::Instance(), &CanvasManager::CanvasesChanged, this, [this]() {
		for (TargetRow *row : rows)
			row->Refresh();
	});
}

void MultistreamDock::StopCanvasTargets(const QString &canvasUuid)
{
	for (StreamTarget *target : targets) {
		const QString uuid = target->Config().canvasUuid;
		if (uuid.isEmpty() || !target->IsActive())
			continue;
		if (canvasUuid.isEmpty() || uuid == canvasUuid)
			target->Stop(true);
	}
}

void MultistreamDock::LeaveCanvas(obs_canvas_t *canvas)
{
	if (!canvas)
		return;
	const QString uuid = QString::fromUtf8(obs_canvas_get_uuid(canvas));
	StopCanvasTargets(uuid);

	const auto busy = [this, &uuid]() {
		for (const StreamTarget *target : targets)
			if (target->SendsCanvas(uuid))
				return true;
		return StreamTarget::EndingOnCanvas(uuid);
	};
	constexpr uint64_t ms = 1000000;
	const uint64_t start = os_gettime_ns();
	uint64_t unused = 0;
	while (busy()) {
		const uint64_t now = os_gettime_ns();
		if (obs_canvas_video_active(canvas))
			unused = 0;
		else if (!unused)
			unused = now;
		else if (now - unused > 200 * ms) /* libobs still tidies up for a moment */
			break;
		if (now - start > 60000 * ms) {
			obs_log(LOG_WARNING, "The streams on canvas '%s' are still running while it is removed",
				obs_canvas_get_name(canvas));
			break;
		}
		os_sleep_ms(5);
	}
}

void MultistreamDock::OpenSettings(int page)
{
	if (!settings)
		settings = new SettingsDialog(this, static_cast<QWidget *>(obs_frontend_get_main_window()));
	if (page >= 0)
		settings->ShowPage(page);
	settings->show();
	settings->raise();
	settings->activateWindow();
}

MultistreamDock::~MultistreamDock()
{
	Shutdown();
}

StreamTarget *MultistreamDock::CreateTarget(const TargetConfig &config)
{
	auto *target = new StreamTarget(config, this);
	targets.append(target);
	return target;
}

void MultistreamDock::RebuildRows()
{
	for (TargetRow *row : rows)
		row->deleteLater();
	rows.clear();

	for (StreamTarget *target : targets) {
		QVBoxLayout *layout = target->Config().IsRecord() ? recordLayout : streamLayout;
		auto *row = new TargetRow(target, streamHint->parentWidget());
		layout->addWidget(row);
		rows.append(row);
	}
	streamHint->setVisible(Targets(QStringLiteral("stream")).isEmpty());
	recordHint->setVisible(Targets(QStringLiteral("record")).isEmpty());
}

QList<StreamTarget *> MultistreamDock::Targets(const QString &kind) const
{
	QList<StreamTarget *> list;
	for (StreamTarget *target : targets)
		if (target->Config().kind == kind)
			list.append(target);
	return list;
}

QString MultistreamDock::ProfileFile()
{
	char *dir = obs_frontend_get_current_profile_path();
	const QString path = dir && *dir ? QString::fromUtf8(dir) + QStringLiteral("/dragoncast.json") : QString();
	bfree(dir);
	return path;
}

void MultistreamDock::LoadTargets()
{
	loadedFile = ProfileFile();
	const QByteArray path = loadedFile.toUtf8();
	obs_data_t *root = path.isEmpty() ? nullptr : obs_data_create_from_json_file_safe(path.constData(), "bak");

	/* Default: one after the other, 2 s apart. Enough for each output to set
	 * up its encoder and connection before the next one starts, and short
	 * enough that all are live within seconds. */
	staggeredStart = true;
	startDelay = 2;
	if (root) {
		obs_data_set_default_bool(root, "start_staggered", true);
		obs_data_set_default_int(root, "start_delay", 2);
		staggeredStart = obs_data_get_bool(root, "start_staggered");
		startDelay = std::clamp((int)obs_data_get_int(root, "start_delay"), 1, 60);
		obs_data_array_t *array = obs_data_get_array(root, "targets");
		const size_t count = obs_data_array_count(array);
		for (size_t i = 0; i < count; i++) {
			obs_data_t *item = obs_data_array_item(array, i);
			TargetConfig cfg;
			cfg.Load(item);
			if (cfg.id.isEmpty())
				cfg.id = QUuid::createUuid().toString(QUuid::WithoutBraces).left(8);
			CreateTarget(cfg);
			obs_data_release(item);
		}
		obs_data_array_release(array);
		obs_data_release(root);
	}

	RebuildRows();
}

static QByteArray ConfigJson(const TargetConfig &config)
{
	obs_data_t *data = obs_data_create();
	config.Save(data);
	const QByteArray json(obs_data_get_json(data));
	obs_data_release(data);
	return json;
}

/* After a profile switch: load the streams and recordings of the new profile.
 * Ones that are unchanged (renamed or duplicated profile) keep running. */
void MultistreamDock::OnProfileChanged()
{
	if (ProfileFile() == loadedFile)
		return;

	startGeneration++;
	const QList<StreamTarget *> old = targets;
	targets.clear();
	LoadTargets();

	for (int i = 0; i < targets.size(); i++) {
		for (StreamTarget *previous : old) {
			if (previous->Config().id == targets[i]->Config().id &&
			    ConfigJson(previous->Config()) == ConfigJson(targets[i]->Config())) {
				delete targets[i];
				targets[i] = previous;
				break;
			}
		}
	}
	for (StreamTarget *previous : old)
		if (!targets.contains(previous))
			delete previous; /* force-stops a running output */

	RebuildRows();
	emit TargetsChanged();
}

void MultistreamDock::SaveTargets()
{
	/* Only into the profile the list was loaded from */
	if (loadedFile.isEmpty() || loadedFile != ProfileFile())
		return;

	obs_data_t *root = obs_data_create();
	obs_data_array_t *array = obs_data_array_create();
	for (StreamTarget *target : targets) {
		obs_data_t *item = obs_data_create();
		target->Config().Save(item);
		obs_data_array_push_back(array, item);
		obs_data_release(item);
	}
	obs_data_set_array(root, "targets", array);
	obs_data_array_release(array);
	obs_data_set_bool(root, "start_staggered", staggeredStart);
	obs_data_set_int(root, "start_delay", startDelay);

	const QByteArray path = loadedFile.toUtf8();
	if (!obs_data_save_json_safe(root, path.constData(), "tmp", "bak"))
		obs_log(LOG_WARNING, "Could not save %s", path.constData());
	obs_data_release(root);
}

void MultistreamDock::TargetsModified()
{
	SaveTargets();
	RebuildRows();
	emit TargetsChanged();
}

void MultistreamDock::AddTarget(const QString &kind, QWidget *dialogParent)
{
	TargetConfig cfg;
	cfg.kind = kind;
	cfg.id = QUuid::createUuid().toString(QUuid::WithoutBraces).left(8);
	cfg.name = T(cfg.IsRecord() ? "NewRecordName" : "NewTargetName").arg(Targets(kind).size() + 1);

	TargetDialog dialog(cfg, true, dialogParent);
	if (dialog.exec() != QDialog::Accepted)
		return;

	CreateTarget(dialog.Result());
	TargetsModified();
}

void MultistreamDock::EditTarget(StreamTarget *target, QWidget *dialogParent)
{
	if (!targets.contains(target) || target->IsActive())
		return;

	TargetDialog dialog(target->Config(), false, dialogParent);
	if (dialog.exec() != QDialog::Accepted)
		return;

	target->SetConfig(dialog.Result());
	TargetsModified();
}

void MultistreamDock::DuplicateTarget(StreamTarget *target)
{
	if (!targets.contains(target))
		return;
	TargetConfig cfg = target->Config();
	cfg.id = QUuid::createUuid().toString(QUuid::WithoutBraces).left(8);
	cfg.name = T("CopyName").arg(cfg.name);
	CreateTarget(cfg);
	targets.move(targets.size() - 1, targets.indexOf(target) + 1);
	TargetsModified();
}

void MultistreamDock::DeleteTarget(StreamTarget *target, QWidget *dialogParent)
{
	if (!targets.contains(target) || target->IsActive())
		return;

	if (!AskYesNo(dialogParent, T("Confirm.DeleteTitle"), T("Confirm.DeleteText").arg(target->Config().name)))
		return;

	targets.removeAll(target);
	target->deleteLater();
	TargetsModified();
}

void MultistreamDock::MoveTarget(StreamTarget *target, int delta)
{
	/* Up and down within streams or within recordings */
	const QList<StreamTarget *> same = Targets(target->Config().kind);
	const int pos = same.indexOf(target);
	if (pos < 0 || pos + delta < 0 || pos + delta >= same.size())
		return;
	targets.move(targets.indexOf(target), targets.indexOf(same[pos + delta]));
	TargetsModified();
}

void MultistreamDock::SetStartMode(bool staggered, int delaySeconds)
{
	delaySeconds = std::clamp(delaySeconds, 1, 60);
	if (staggered == staggeredStart && delaySeconds == startDelay)
		return;
	staggeredStart = staggered;
	startDelay = delaySeconds;
	SaveTargets();
}

/* OBS' own stream belongs to the streams when it is listed there */
static bool HasObsStream(const QString &kind)
{
	return kind != QStringLiteral("record") && ObsStreamReady() && ReadObsStream().signedIn;
}

void MultistreamDock::StartAll(const QString &kind)
{
	const bool withObs = HasObsStream(kind) && !ObsStreamActive();
	QList<QPointer<StreamTarget>> pending;
	QList<QPointer<StreamTarget>> needObs;
	for (StreamTarget *target : targets) {
		if ((!kind.isEmpty() && target->Config().kind != kind) || target->IsActive())
			continue;
		if (withObs && target->Config().UsesObsEncoder()) {
			needObs.append(target);
			continue;
		}
		/* Recordings start at once; streams follow the start mode */
		if (staggeredStart && !target->Config().IsRecord())
			pending.append(target);
		else
			target->Start();
	}

	const int generation = startGeneration;
	if (withObs) {
		/* The first in the list. Queued: OBS may show a dialog, which must
		 * not hold up the others */
		QTimer::singleShot(0, this, [this, generation, needObs]() {
			if (generation != startGeneration || shuttingDown)
				return;
			StartObsStream();
			/* These share its encoder: there is none before it is up */
			WhenObsStreamSettled(this, [this, generation, needObs](bool) {
				if (generation != startGeneration || shuttingDown)
					return;
				for (const QPointer<StreamTarget> &target : needObs)
					if (target && targets.contains(target) && !target->IsActive())
						target->Start();
			});
		});
	} else if (!pending.isEmpty()) {
		pending.takeFirst()->Start();
	}
	for (int i = 0; i < pending.size(); i++) {
		QPointer<StreamTarget> target = pending[i];
		QTimer::singleShot((i + 1) * startDelay * 1000, this, [this, target, generation]() {
			if (generation == startGeneration && !shuttingDown && target && targets.contains(target) &&
			    !target->IsActive())
				target->Start();
		});
	}
}

void MultistreamDock::StopAll(const QString &kind)
{
	startGeneration++;
	for (StreamTarget *target : targets)
		if ((kind.isEmpty() || target->Config().kind == kind) && target->IsActive())
			target->Stop();
	if (HasObsStream(kind))
		StopObsStream();
}

void MultistreamDock::OnMainStreamStarted()
{
	for (StreamTarget *target : Targets(QStringLiteral("stream")))
		if (target->Config().autoStart && !target->IsActive())
			target->Start();
}

void MultistreamDock::OnMainStreamStopping()
{
	for (StreamTarget *target : Targets(QStringLiteral("stream")))
		if (target->Config().autoStart && target->IsActive())
			target->Stop();
}

void MultistreamDock::OnMainRecordingStarted()
{
	for (StreamTarget *target : Targets(QStringLiteral("record")))
		if (target->Config().autoStart && !target->IsActive())
			target->Start();
}

void MultistreamDock::OnMainRecordingStopping()
{
	for (StreamTarget *target : Targets(QStringLiteral("record")))
		if (target->Config().autoStart && target->IsActive())
			target->Stop();
}

void MultistreamDock::Shutdown()
{
	if (shuttingDown)
		return;
	shuttingDown = true;

	if (settings)
		settings->close();

	bitrateTimer->stop();
	SaveTargets();

	/* Destroying the targets force-stops and releases their outputs. */
	for (TargetRow *row : rows)
		delete row;
	rows.clear();
	const QList<StreamTarget *> old = targets;
	targets.clear();
	/* The Stream and Aufnahme docks drop their rows before the targets go */
	emit TargetsChanged();
	qDeleteAll(old);
	/* OBS unloads the encoders next */
	StreamTarget::FinishEndings(90);
}

/* ------------------------------------------------------------------------- */

TargetListDock::TargetListDock(MultistreamDock *o, const QString &k, QWidget *parent)
	: QWidget(parent),
	  owner(o),
	  kind(k)
{
	const bool record = kind == QStringLiteral("record");

	auto *layout = new QVBoxLayout(this);
	layout->setContentsMargins(4, 4, 4, 4);

	auto *buttons = new QHBoxLayout();
	auto *startAll = new QPushButton(T("StartAll"), this);
	auto *stopAll = new QPushButton(T("StopAll"), this);
	auto *settingsButton = new QToolButton(this);
	settingsButton->setText(QString(QChar(0x2699)));
	settingsButton->setToolTip(T("Settings.Title"));
	settingsButton->setAutoRaise(true);
	buttons->addWidget(startAll);
	buttons->addWidget(stopAll);
	buttons->addStretch(1);
	buttons->addWidget(settingsButton);
	layout->addLayout(buttons);

	auto *scroll = new QScrollArea(this);
	scroll->setWidgetResizable(true);
	scroll->setFrameShape(QFrame::NoFrame);
	auto *listWidget = new QWidget(scroll);
	auto *listLayout = new QVBoxLayout(listWidget);
	listLayout->setContentsMargins(0, 0, 0, 0);
	if (!record) {
		obsRow = new ObsStreamRow(listWidget);
		listLayout->addWidget(obsRow);
	}
	rowsLayout = new QVBoxLayout();
	rowsLayout->setContentsMargins(0, 0, 0, 0);
	listLayout->addLayout(rowsLayout);
	emptyHint = new QLabel(T(record ? "NoRecordings" : "NoStreams"), listWidget);
	emptyHint->setWordWrap(true);
	emptyHint->setProperty("class", QStringLiteral("text-muted"));
	listLayout->addWidget(emptyHint);
	listLayout->addStretch(1);
	scroll->setWidget(listWidget);
	layout->addWidget(scroll, 1);

	connect(startAll, &QPushButton::clicked, this, [this]() {
		if (owner)
			owner->StartAll(kind);
	});
	connect(stopAll, &QPushButton::clicked, this, [this]() {
		if (owner)
			owner->StopAll(kind);
	});
	connect(settingsButton, &QToolButton::clicked, this, [this, record]() {
		if (owner)
			owner->OpenSettings(record ? 1 : 0);
	});

	auto *timer = new QTimer(this);
	timer->setInterval(1000);
	connect(timer, &QTimer::timeout, this, [this]() {
		for (TargetRow *row : rows)
			row->UpdateBitrate();
		if (obsRow)
			obsRow->Update();
	});
	timer->start();

	if (owner)
		connect(owner, &MultistreamDock::TargetsChanged, this, &TargetListDock::RebuildRows);
	connect(CanvasManager::Instance(), &CanvasManager::CanvasesChanged, this, [this]() {
		for (TargetRow *row : rows)
			row->Refresh();
	});
	RebuildRows();
}

void TargetListDock::RebuildRows()
{
	/* Immediately: the targets of the old rows may be deleted right after */
	qDeleteAll(rows);
	rows.clear();

	const QList<StreamTarget *> targets = owner ? owner->Targets(kind) : QList<StreamTarget *>();
	for (StreamTarget *target : targets) {
		auto *row = new TargetRow(target, emptyHint->parentWidget());
		rowsLayout->addWidget(row);
		rows.append(row);
	}
	emptyHint->setVisible(targets.isEmpty());
}
