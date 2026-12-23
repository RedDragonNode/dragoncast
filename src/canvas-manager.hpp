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

#include <QElapsedTimer>
#include <QHash>
#include <QList>
#include <QObject>
#include <QString>
#include <QTimer>

/* How a canvas changes its scene */
struct CanvasTransition {
	enum Type { Cut, Fade, Stinger };
	Type type = Cut;
	int fadeMs = 300;
	QString stingerPath;
	/* When the stinger covers the picture and the scene changes behind it */
	int stingerPointMs = 500;
};

/* Settings of an additional canvas created by this plugin. OBS saves the
 * canvas and its scenes in the scene collection, but not its resolution
 * and active scene, so these are stored in the collection's module data. */
struct CanvasInfo {
	QString uuid;
	int width = 1080;
	int height = 1920;
	int fpsNum = 30;
	int fpsDen = 1;
	QString activeScene;
	/* Folders and colours of its scene list (SceneTree model) */
	QString sceneTree;
	/* Coupled scenes: OBS scene UUID -> scene UUID of this canvas */
	QHash<QString, QString> links;
	/* Where its dock was (JSON), to put it back after switching collections */
	QString dockState;
	CanvasTransition transition;
};

class CanvasManager : public QObject {
	Q_OBJECT

public:
	static CanvasManager *Instance();

	/* Scene collection data (obs_frontend_add_save_callback) */
	void Save(obs_data_t *data);
	void Load(obs_data_t *data);
	void Clear();

	QList<CanvasInfo> Canvases() const { return canvases; }
	const CanvasInfo *Find(const QString &uuid) const;

	/* Returns a new reference or nullptr */
	obs_canvas_t *GetCanvas(const QString &uuid) const;
	QString CanvasName(const QString &uuid) const;

	QString CreateCanvas(const QString &name, int width, int height, int fpsNum, int fpsDen);
	bool UpdateCanvas(const QString &uuid, const QString &name, int width, int height, int fpsNum, int fpsDen);
	void RemoveCanvas(const QString &uuid);
	/* Own order of the list: one place up (-1) or down (+1) */
	void MoveCanvas(const QString &uuid, int delta);
	void SetActiveScene(const QString &uuid, const QString &sceneName);
	void SetSceneTree(const QString &uuid, const QString &json);
	void SetDockState(const QString &uuid, const QString &json);

	/* The scene a canvas shows; while a transition runs, the scene it leads to.
	 * New reference or nullptr. */
	static obs_source_t *CurrentScene(obs_canvas_t *canvas);
	void SetTransition(const QString &uuid, const CanvasTransition &transition);
	/* Show another scene, with the transition of the canvas */
	void SwitchScene(const QString &uuid, obs_source_t *scene);
	/* End a running transition at once: the canvas shows the new scene */
	void FinishTransition(const QString &uuid);
	/* Also release the transition sources; the settings stay */
	void DropAllTransitions();

	/* Couple a canvas scene with an OBS scene (empty canvasScene: uncouple) */
	void SetLink(const QString &uuid, const QString &obsScene, const QString &canvasScene);
	/* Switch every canvas whose scenes are coupled with this OBS scene */
	void FollowMainScene(const QString &obsScene);
	/* The transition of the main canvas started: canvases with their own
	 * transition start together with it */
	void FollowMainTransition();

	static bool FillVideoInfo(obs_video_info &ovi, int width, int height, int fpsNum, int fpsDen);

signals:
	void CanvasesChanged();
	void CanvasCreated(const QString &uuid);
	/* Emitted before a canvas is removed or reset so outputs can stop */
	void CanvasAboutToChange(const QString &uuid);
	/* The settings window asks to show the dock of a canvas */
	void ShowDockRequested(const QString &uuid);
	/* The user deleted a canvas (not emitted when the scene collection changes) */
	void CanvasRemoved(const QString &uuid);
	void LinksChanged(const QString &uuid);

private:
	struct TransitionState {
		obs_source_t *source = nullptr; /* private OBS transition, kept for the next switch */
		bool running = false;
		QElapsedTimer overdue; /* its time is up, but OBS has not ended it yet */
	};

	CanvasManager();
	void Apply(CanvasInfo &info);
	void Follow(const QString &obsScene, bool onlyWithTransition);
	obs_source_t *TransitionSource(const CanvasInfo &info);
	void DropTransition(const QString &uuid);
	void CheckTransitions();

	QList<CanvasInfo> canvases;
	QHash<QString, TransitionState> transitions;
	QTimer transitionTimer;
};
