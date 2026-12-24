/*
DragonCast - multistreaming plugin for OBS Studio
Copyright (C) 2026 RedDragonNode

This program is free software; you can redistribute it and/or modify
it under the terms of the GNU General Public License as published by
the Free Software Foundation; either version 2 of the License, or
(at your option) any later version.
*/

#pragma once

#include <QLineF>
#include <QPointer>
#include <QVector>

#include <mutex>

#include <obs.h>
#include <graphics/matrix4.h>

#include <QWidget>

#include <vector>

class QDialog;
class QListWidget;
class QListWidgetItem;
class QLabel;
class QPushButton;
class QToolButton;
class QMenu;
class SceneTree;
struct SceneEntry;

/* Live preview of a canvas, drawn by libobs into a native window. Sources
 * can be selected, moved and scaled with the mouse like in the OBS preview;
 * the selection is the scene item's own (obs_sceneitem_select). */
class CanvasPreview : public QWidget {
	Q_OBJECT

public:
	CanvasPreview(obs_canvas_t *canvas, QWidget *parent = nullptr);
	~CanvasPreview() override;

	QPaintEngine *paintEngine() const override { return nullptr; }

signals:
	/* A source was selected in the preview (-1: nothing) */
	void ItemSelected(qint64 id);
	/* Right-click (after selecting what is under the mouse), Del, F2 */
	void MenuRequested(const QPoint &globalPos);
	void RemoveRequested();
	void RenameRequested();

protected:
	void showEvent(QShowEvent *event) override;
	void resizeEvent(QResizeEvent *event) override;
	bool event(QEvent *event) override;
	void mousePressEvent(QMouseEvent *event) override;
	void mouseMoveEvent(QMouseEvent *event) override;
	void mouseReleaseEvent(QMouseEvent *event) override;
	void keyPressEvent(QKeyEvent *event) override;

private:
	enum class DragMode { None, Move, Resize };

	static void Draw(void *data, uint32_t cx, uint32_t cy);
	void CreateDisplay();
	void DestroyDisplay();
	QSize PixelSize() const;

	/* Current scene of the canvas (new reference) */
	obs_source_t *SceneSource() const;
	/* Canvas pixels per widget pixel, and the canvas origin in the widget */
	bool Mapping(float &scale, QPointF &origin, QSizeF &base) const;
	QPointF ToCanvas(const QPointF &widgetPos) const;
	obs_sceneitem_t *ItemAt(obs_scene_t *scene, const QPointF &canvasPos) const;
	int CornerAt(obs_sceneitem_t *item, const QPointF &canvasPos) const;
	void SelectOnly(obs_scene_t *scene, obs_sceneitem_t *item);
	void UpdateCursor(const QPointF &canvasPos);
	/* OBS' snapping (its settings): offset for a box moved to tl..br */
	QPointF SnapOffset(obs_scene_t *scene, obs_sceneitem_t *moving, const QRectF &box, float clampDist,
			   bool sources);
	void SetGuides(const QVector<QLineF> &lines);

	obs_weak_canvas_t *weakCanvas;
	obs_display_t *display = nullptr;

	DragMode dragMode = DragMode::None;
	int64_t dragItem = -1;
	QPointF dragStart;
	QPointF startPos;
	QPointF startScale;
	QPointF startBounds;
	int dragCorner = 0;
	QPointF fixedCanvas;
	matrix4 startInverse;
	/* Snap guide lines while dragging (canvas coordinates), drawn on the
	 * graphics thread */
	std::mutex guideMutex;
	QVector<QLineF> guides;
};

/* One row of the canvas source list. The class name is the one of the rows in
 * the OBS sources dock on purpose: the OBS theme styles both alike (row height,
 * padding, font), so the canvas list looks exactly like the OBS one. */
class SourceTreeItem : public QWidget {
	Q_OBJECT

public:
	using QWidget::QWidget;
};

class CanvasDock : public QWidget {
	Q_OBJECT

public:
	CanvasDock(obs_canvas_t *canvas, QWidget *parent = nullptr);
	~CanvasDock() override;

	QString Uuid() const { return uuid; }

public slots:
	void RefreshScenes();
	void RefreshSources();

private:
	obs_canvas_t *Canvas() const; /* new reference or nullptr */
	obs_scene_t *CurrentScene() const;
	obs_sceneitem_t *SelectedItem() const;
	void WatchScene(obs_source_t *sceneSource);

	void AddScene();
	void RemoveScene(const QString &sceneUuid);
	void RenameScene(const QString &sceneUuid);
	void SceneSelected(const QString &sceneUuid);
	obs_source_t *FindScene(const QString &sceneUuid) const; /* new reference */
	void SourceOrderChanged();
	QWidget *CreateSourceRow(obs_sceneitem_t *sceneItem, QWidget *parent);

	void FillAddMenu(QMenu *menu);
	void OpenAddSource();
	static QList<SceneEntry> MainScenes();
	void FillLinkMenu(QMenu *menu, const QString &sceneUuid);
	void AddExistingDirectly(QDialog *dialog);
	void StopRedirect();
	void RenameSource(obs_source_t *source);
	void MoveToCanvas(obs_sceneitem_t *item, bool visible);
	static void OnRedirectItemAdd(void *data, calldata_t *cd);
	void AddNewSource(const QString &id);
	void AddExistingSource(obs_source_t *source, bool visible = true);
	void RemoveSource();
	void MoveSource(enum obs_order_movement movement);
	void FitSource(enum obs_bounds_type type);
	void ShowSourceMenu(const QPoint &pos);
	/* The same menu as OBS' preview and sources dock */
	void ShowContextMenu(const QPoint &globalPos);
	void FillTransformMenu(QMenu *menu, obs_sceneitem_t *item);
	void FillProjectorMenu(QMenu *menu, bool canvasProjector, obs_source_t *source);
	void SourceItemChanged(QListWidgetItem *item);
	void SelectInScene();
	void PreviewSelected(qint64 id);

	static void OnSceneSignal(void *data, calldata_t *cd);
	static void OnCanvasSignal(void *data, calldata_t *cd);

	QString uuid;
	obs_weak_canvas_t *weakCanvas;
	obs_source_t *watchedScene = nullptr;
	/* OBS's "add source" dialog while it adds for this canvas, and the main
	 * scenes watched meanwhile */
	QPointer<QDialog> addDialog;
	std::vector<obs_source_t *> redirectScenes;

	CanvasPreview *preview;
	SceneTree *sceneTree;
	QListWidget *sourceList;
	QToolButton *addSourceButton;
	bool updating = false;
	bool refreshQueued = false;
};
