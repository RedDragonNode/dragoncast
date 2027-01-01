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

#include <QFrame>
#include <QList>
#include <QPointer>
#include <QWidget>

class QLabel;
class QPushButton;
class QVBoxLayout;
class QTimer;
class SettingsDialog;

class TargetRow : public QFrame {
	Q_OBJECT

public:
	TargetRow(StreamTarget *target, QWidget *parent = nullptr);

	StreamTarget *Target() const { return target; }
	void Refresh();
	void UpdateBitrate();

private:
	StreamTarget *target;
	QLabel *dot;
	QLabel *nameLabel;
	QLabel *statusLabel;
	QPushButton *startStop;

	uint64_t lastBytes = 0;
	qint64 lastTime = 0;
	int kbps = 0;
};

class MultistreamDock;
class ObsStreamRow;

/* Dock with only the streams or only the recordings; the targets belong to
 * the main DragonCast dock, this one just shows and starts them */
class TargetListDock : public QWidget {
	Q_OBJECT

public:
	TargetListDock(MultistreamDock *owner, const QString &kind, QWidget *parent = nullptr);

private:
	void RebuildRows();

	QPointer<MultistreamDock> owner;
	QString kind;
	/* OBS' own stream, only in the dock with the streams */
	ObsStreamRow *obsRow = nullptr;
	QVBoxLayout *rowsLayout;
	QLabel *emptyHint;
	QList<TargetRow *> rows;
};

class MultistreamDock : public QWidget {
	Q_OBJECT

public:
	explicit MultistreamDock(QWidget *parent = nullptr);
	~MultistreamDock() override;

	/* Streams and recordings belong to the OBS profile: they are kept in
	 * dragoncast.json in the profile folder (copied along when OBS
	 * duplicates or renames a profile) */
	void LoadTargets();
	void SaveTargets();
	void OnProfileChanged();

	/* All streams and recordings, or only one kind ("stream" / "record") */
	void StartAll(const QString &kind = QString());
	void StopAll(const QString &kind = QString());
	void OnMainStreamStarted();
	void OnMainStreamStopping();
	void OnMainRecordingStarted();
	void OnMainRecordingStopping();
	void Shutdown();
	/* Force-stops destinations that use the given canvas (empty: all extra canvases) */
	void StopCanvasTargets(const QString &canvasUuid);
	/* Before OBS frees the canvas or its video: stops them and waits until
	 * their encoders have let go of it (not until they have ended) */
	void LeaveCanvas(obs_canvas_t *canvas);

	/* Opens the settings window (one instance), page 0 = streams, 1 = recordings,
	 * 2 = canvases, 3 = design, 4 = layouts */
	void OpenSettings(int page = -1);

	/* Stream and recording management, used by the settings window;
	 * kind is "stream" or "record" */
	QList<StreamTarget *> Targets() const { return targets; }
	QList<StreamTarget *> Targets(const QString &kind) const;
	void AddTarget(const QString &kind, QWidget *dialogParent);
	void EditTarget(StreamTarget *target, QWidget *dialogParent);
	void DuplicateTarget(StreamTarget *target);
	void DeleteTarget(StreamTarget *target, QWidget *dialogParent);
	void MoveTarget(StreamTarget *target, int delta);

	/* "Start all" for streams: all at once, or one after the other with a
	 * pause in between (spreads the load of encoders and connections) */
	bool StaggeredStart() const { return staggeredStart; }
	int StartDelay() const { return startDelay; }
	void SetStartMode(bool staggered, int delaySeconds);

signals:
	void TargetsChanged();

private:
	StreamTarget *CreateTarget(const TargetConfig &config);
	void TargetsModified();
	void RebuildRows();
	static QString ProfileFile();

	QList<StreamTarget *> targets;
	QList<TargetRow *> rows;
	QString loadedFile;
	bool staggeredStart = true;
	int startDelay = 2;
	/* Raised by "stop all": pending staggered starts are dropped */
	int startGeneration = 0;

	QVBoxLayout *streamLayout;
	QVBoxLayout *recordLayout;
	QLabel *streamHint;
	/* OBS' own stream, when OBS is signed in to a platform */
	ObsStreamRow *obsRow = nullptr;
	QLabel *recordHint;
	QTimer *bitrateTimer;
	QPointer<SettingsDialog> settings;
	bool shuttingDown = false;
};
