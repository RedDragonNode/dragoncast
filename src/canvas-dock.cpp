/*
DragonCast - multistreaming plugin for OBS Studio
Copyright (C) 2026 RedDragonNode

This program is free software; you can redistribute it and/or modify
it under the terms of the GNU General Public License as published by
the Free Software Foundation; either version 2 of the License, or
(at your option) any later version.
*/

#include "canvas-dock.hpp"
#include "ask.hpp"
#include "canvas-manager.hpp"
#include "scene-tree.hpp"
#include "plugin-icons.hpp"
#include "obs-style.hpp"
#include "new-scene-dialog.hpp"
#include "source-search.hpp"
#include "canvas-projector.hpp"

#include <obs-module.h>
#include <obs-frontend-api.h>
#include <util/config-file.h>

#include <QAbstractButton>
#include <QAction>
#include <functional>
#include <QKeySequence>
#include <QScreen>
#include <QGuiApplication>
#include <QHash>
#include <QCursor>
#include <QDialog>
#include <QCheckBox>
#include <QToolBar>
#include <QAbstractItemModel>
#include <QHBoxLayout>
#include <QInputDialog>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QLabel>
#include <QListWidget>
#include <QMenu>
#include <QMessageBox>
#include <QShortcut>
#include <QPointer>
#include <QPushButton>
#include <QResizeEvent>
#include <QShowEvent>
#include <QSplitter>
#include <QThread>
#include <QToolButton>
#include <QVBoxLayout>
#include <QWindow>

#include <algorithm>
#include <cmath>
#include <vector>

static QString T(const char *key)
{
	return QString::fromUtf8(obs_module_text(key));
}

static QString Str(const char *s)
{
	return QString::fromUtf8(s ? s : "");
}

/* ------------------------------------------------------------------------- */
/* Preview                                                                   */

static const float HandlePixels = 9.0f;
static void CenterItem(obs_canvas_t *canvas, obs_sceneitem_t *it, bool h, bool v);
/* Free room around the canvas, like the OBS preview: sources reaching past
 * the edge stay visible (striped) and can be grabbed there */
static const double PreviewMargin = 0.07;

/* Where the canvas sits in a preview of this size: scale and top-left corner */
static bool PreviewLayout(double cx, double cy, double baseW, double baseH, double &scale, double &x, double &y)
{
	if (cx <= 0 || cy <= 0 || baseW <= 0 || baseH <= 0)
		return false;
	const double availW = cx * (1.0 - 2.0 * PreviewMargin);
	const double availH = cy * (1.0 - 2.0 * PreviewMargin);
	scale = std::min(availW / baseW, availH / baseH);
	x = (cx - baseW * scale) / 2.0;
	y = (cy - baseH * scale) / 2.0;
	return scale > 0.0;
}

/* Corners of a scene item in canvas coordinates: 0 top left, 1 top right,
 * 2 bottom left, 3 bottom right (in the item's own orientation) */
static void ItemCorners(obs_sceneitem_t *item, vec3 corners[4])
{
	matrix4 m;
	obs_sceneitem_get_box_transform(item, &m);
	const float unit[4][2] = {{0.0f, 0.0f}, {1.0f, 0.0f}, {0.0f, 1.0f}, {1.0f, 1.0f}};
	for (int i = 0; i < 4; i++) {
		vec3 p;
		vec3_set(&p, unit[i][0], unit[i][1], 0.0f);
		vec3_transform(&corners[i], &p, &m);
	}
}

struct SelectionDraw {
	float canvasPerPixel;
};

static bool DrawSelectedItem(obs_scene_t *, obs_sceneitem_t *item, void *param)
{
	/* A locked source shows no frame: it cannot be moved anyway */
	if (!obs_sceneitem_selected(item) || !obs_sceneitem_visible(item) || obs_sceneitem_locked(item))
		return true;

	const float px = static_cast<SelectionDraw *>(param)->canvasPerPixel;
	vec3 c[4];
	ItemCorners(item, c);

	/* Outline, two pixels wide */
	for (int pass = 0; pass < 2; pass++) {
		const float o = pass * px;
		gs_render_start(true);
		gs_vertex2f(c[0].x - o, c[0].y - o);
		gs_vertex2f(c[1].x + o, c[1].y - o);
		gs_vertex2f(c[3].x + o, c[3].y + o);
		gs_vertex2f(c[2].x - o, c[2].y + o);
		gs_vertex2f(c[0].x - o, c[0].y - o);
		gs_render_stop(GS_LINESTRIP);
	}

	/* Corner handles */
	const float size = HandlePixels * px;
	for (int i = 0; i < 4; i++) {
		gs_matrix_push();
		gs_matrix_translate3f(c[i].x - size / 2.0f, c[i].y - size / 2.0f, 0.0f);
		gs_matrix_scale3f(size, size, 1.0f);
		gs_draw_sprite(nullptr, 0, 1, 1);
		gs_matrix_pop();
	}
	return true;
}

/* ---- Overflow: the parts of sources outside the canvas, striped ---- */

struct OverflowDraw {
	float stripe;
	float viewLeft, viewTop, scale;
	gs_eparam_t *color;
};

static void StripeQuad(float x0, float y0, float x1, float y1, float x2, float y2, float x3, float y3)
{
	gs_vertex2f(x0, y0);
	gs_vertex2f(x1, y1);
	gs_vertex2f(x2, y2);
	gs_vertex2f(x0, y0);
	gs_vertex2f(x2, y2);
	gs_vertex2f(x3, y3);
}

static bool DrawOverflowItem(obs_scene_t *, obs_sceneitem_t *item, void *param)
{
	/* Like OBS: only the selected source, and only while it is not locked */
	if (!obs_sceneitem_visible(item) || !obs_sceneitem_selected(item) || obs_sceneitem_locked(item))
		return true;
	auto *d = static_cast<OverflowDraw *>(param);
	vec3 c[4];
	ItemCorners(item, c);
	float minX = c[0].x, maxX = c[0].x, minY = c[0].y, maxY = c[0].y;
	for (const vec3 &v : c) {
		minX = std::min(minX, v.x);
		maxX = std::max(maxX, v.x);
		minY = std::min(minY, v.y);
		maxY = std::max(maxY, v.y);
	}
	if (maxX - minX < 1.0f || maxY - minY < 1.0f)
		return true;

	/* Only inside the item's box (screen pixels, from the top-left) */
	gs_rect rect;
	rect.x = (int)std::floor((minX - d->viewLeft) * d->scale);
	rect.y = (int)std::floor((minY - d->viewTop) * d->scale);
	rect.cx = (int)std::ceil((maxX - minX) * d->scale) + 1;
	rect.cy = (int)std::ceil((maxY - minY) * d->scale) + 1;
	gs_set_scissor_rect(&rect);

	vec4 dark, light;
	vec4_from_rgba(&dark, 0xFF4C4C4C);
	vec4_from_rgba(&light, 0xFF8C8C8C);
	gs_effect_set_vec4(d->color, &dark);
	gs_render_start(true);
	StripeQuad(minX, minY, maxX, minY, maxX, maxY, minX, maxY);
	gs_render_stop(GS_TRIS);

	/* Diagonal stripes */
	gs_effect_set_vec4(d->color, &light);
	gs_render_start(true);
	const float s = d->stripe;
	const float h = maxY - minY;
	for (float x = minX - h; x < maxX; x += 2.0f * s)
		StripeQuad(x, maxY, x + s, maxY, x + s + h, minY, x + h, minY);
	gs_render_stop(GS_TRIS);
	return true;
}

/* ---- Snapping, the same rules and settings as the OBS preview ---- */

struct SnapSettings {
	bool enabled = true;
	bool screen = true;
	bool sources = true;
	bool center = false;
	double distance = 10.0;
};

static SnapSettings ReadSnapSettings()
{
	SnapSettings s;
	config_t *cfg = obs_frontend_get_user_config();
	if (!cfg)
		return s;
	config_set_default_bool(cfg, "BasicWindow", "SnappingEnabled", true);
	config_set_default_bool(cfg, "BasicWindow", "ScreenSnapping", true);
	config_set_default_bool(cfg, "BasicWindow", "SourceSnapping", true);
	config_set_default_bool(cfg, "BasicWindow", "CenterSnapping", false);
	config_set_default_double(cfg, "BasicWindow", "SnapDistance", 10.0);
	s.enabled = config_get_bool(cfg, "BasicWindow", "SnappingEnabled");
	s.screen = config_get_bool(cfg, "BasicWindow", "ScreenSnapping");
	s.sources = config_get_bool(cfg, "BasicWindow", "SourceSnapping");
	s.center = config_get_bool(cfg, "BasicWindow", "CenterSnapping");
	s.distance = config_get_double(cfg, "BasicWindow", "SnapDistance");
	return s;
}

static bool TryEdgeSnap(double moveAxis, double checkAxis, double clampDist, double &offset)
{
	if (std::fabs(checkAxis - moveAxis) < clampDist && std::fabs(offset) < 1e-4) {
		offset = checkAxis - moveAxis;
		return true;
	}
	return false;
}

static QRectF ItemRect(obs_sceneitem_t *item)
{
	vec3 c[4];
	ItemCorners(item, c);
	float minX = c[0].x, maxX = c[0].x, minY = c[0].y, maxY = c[0].y;
	for (const vec3 &v : c) {
		minX = std::min(minX, v.x);
		maxX = std::max(maxX, v.x);
		minY = std::min(minY, v.y);
		maxY = std::max(maxY, v.y);
	}
	return QRectF(QPointF(minX, minY), QPointF(maxX, maxY));
}

namespace {
struct SourceSnap {
	obs_sceneitem_t *moving;
	QRectF move;
	double clampDist;
	QPointF offset;
	QVector<QLineF> *guides;
	QSizeF screen;
};
} // namespace

/* OBS' rules for the moving box against another source's box */
static bool SnapToSource(obs_scene_t *, obs_sceneitem_t *item, void *param)
{
	auto *d = static_cast<SourceSnap *>(param);
	if (item == d->moving || obs_sceneitem_selected(item) || !obs_sceneitem_visible(item))
		return true;
	const QRectF itemRect = ItemRect(item);
	const QRectF &moveRect = d->move;
	const QPointF centerDelta = moveRect.center() - itemRect.center();

	double itemEdgeX = centerDelta.x() < 0 ? itemRect.left() : itemRect.right();
	double movingEdgeX = centerDelta.x() < 0 ? moveRect.left() : moveRect.right();
	double itemEdgeY = centerDelta.y() < 0 ? itemRect.top() : itemRect.bottom();
	double movingEdgeY = centerDelta.y() < 0 ? moveRect.top() : moveRect.bottom();

	if (std::fabs(centerDelta.x()) > (moveRect.width() + itemRect.width() - d->clampDist * 2) / 2) {
		movingEdgeX = centerDelta.x() < 0 ? moveRect.right() : moveRect.left();
	} else if (moveRect.width() > itemRect.width()) {
		itemEdgeX = centerDelta.x() > 0 ? itemRect.left() : itemRect.right();
		movingEdgeX = centerDelta.x() > 0 ? moveRect.left() : moveRect.right();
	}
	if (std::fabs(centerDelta.y()) > (moveRect.height() + itemRect.height() - d->clampDist * 2) / 2) {
		movingEdgeY = centerDelta.y() < 0 ? moveRect.bottom() : moveRect.top();
	} else if (moveRect.height() > itemRect.height()) {
		itemEdgeY = centerDelta.y() > 0 ? itemRect.top() : itemRect.bottom();
		movingEdgeY = centerDelta.y() > 0 ? moveRect.top() : moveRect.bottom();
	}

	double ox = d->offset.x(), oy = d->offset.y();
	if (TryEdgeSnap(movingEdgeX, itemEdgeX, d->clampDist, ox))
		d->guides->append(QLineF(itemEdgeX, 0, itemEdgeX, d->screen.height()));
	else if (TryEdgeSnap(moveRect.center().x(), itemRect.center().x(), d->clampDist, ox))
		d->guides->append(QLineF(itemRect.center().x(), 0, itemRect.center().x(), d->screen.height()));
	if (TryEdgeSnap(movingEdgeY, itemEdgeY, d->clampDist, oy))
		d->guides->append(QLineF(0, itemEdgeY, d->screen.width(), itemEdgeY));
	else if (TryEdgeSnap(moveRect.center().y(), itemRect.center().y(), d->clampDist, oy))
		d->guides->append(QLineF(0, itemRect.center().y(), d->screen.width(), itemRect.center().y()));
	d->offset = QPointF(ox, oy);
	return true;
}

/* Selection frame of the selected sources (graphics thread) */
static void DrawSelection(obs_canvas_t *canvas, float canvasPerPixel)
{
	obs_source_t *source = obs_canvas_get_channel(canvas, 0);
	obs_scene_t *scene = obs_scene_from_source(source);
	if (scene) {
		gs_effect_t *solid = obs_get_base_effect(OBS_EFFECT_SOLID);
		gs_eparam_t *color = gs_effect_get_param_by_name(solid, "color");
		vec4 red;
		vec4_from_rgba(&red, 0xFF452ED9); /* ABGR: #D92E45 */
		gs_effect_set_vec4(color, &red);

		SelectionDraw param = {canvasPerPixel};
		while (gs_effect_loop(solid, "Solid"))
			obs_scene_enum_items(scene, DrawSelectedItem, &param);
	}
	obs_source_release(source);
}

CanvasPreview::CanvasPreview(obs_canvas_t *canvas, QWidget *parent)
	: QWidget(parent),
	  weakCanvas(obs_canvas_get_weak_canvas(canvas))
{
	setAttribute(Qt::WA_PaintOnScreen);
	setAttribute(Qt::WA_StaticContents);
	setAttribute(Qt::WA_NoSystemBackground);
	setAttribute(Qt::WA_OpaquePaintEvent);
	setAttribute(Qt::WA_DontCreateNativeAncestors);
	setAttribute(Qt::WA_NativeWindow);
	setMinimumSize(120, 200);
	setMouseTracking(true);
	setFocusPolicy(Qt::ClickFocus);
	matrix4_identity(&startInverse);
}

CanvasPreview::~CanvasPreview()
{
	DestroyDisplay();
	obs_weak_canvas_release(weakCanvas);
}

QSize CanvasPreview::PixelSize() const
{
	const qreal ratio = devicePixelRatioF();
	return QSize((int)(width() * ratio), (int)(height() * ratio));
}

void CanvasPreview::CreateDisplay()
{
	if (display || !windowHandle())
		return;

	const QSize size = PixelSize();
	gs_init_data info = {};
	info.cx = (uint32_t)std::max(1, size.width());
	info.cy = (uint32_t)std::max(1, size.height());
	info.format = GS_BGRA;
	info.zsformat = GS_ZS_NONE;
#ifdef _WIN32
	info.window.hwnd = (HWND)winId();
#endif

	/* Same grey around the canvas as in the OBS preview */
	display = obs_display_create(&info, 0xFF4C4C4C);
	if (display)
		obs_display_add_draw_callback(display, Draw, this);
}

void CanvasPreview::DestroyDisplay()
{
	if (!display)
		return;
	obs_display_remove_draw_callback(display, Draw, this);
	obs_display_destroy(display);
	display = nullptr;
}

void CanvasPreview::showEvent(QShowEvent *event)
{
	QWidget::showEvent(event);
	CreateDisplay();
}

void CanvasPreview::resizeEvent(QResizeEvent *event)
{
	QWidget::resizeEvent(event);
	if (display) {
		const QSize size = PixelSize();
		obs_display_resize(display, (uint32_t)std::max(1, size.width()), (uint32_t)std::max(1, size.height()));
	} else if (isVisible()) {
		CreateDisplay();
	}
}

bool CanvasPreview::event(QEvent *e)
{
	/* The native window changes when the dock is floated or docked again */
	if (e->type() == QEvent::WinIdChange) {
		DestroyDisplay();
		if (isVisible())
			CreateDisplay();
	}
	return QWidget::event(e);
}

void CanvasPreview::Draw(void *data, uint32_t cx, uint32_t cy)
{
	auto *self = static_cast<CanvasPreview *>(data);
	obs_canvas_t *canvas = obs_weak_canvas_get_canvas(self->weakCanvas);
	if (!canvas)
		return;

	obs_video_info ovi;
	double scale = 0, x = 0, y = 0;
	if (obs_canvas_has_video(canvas) && obs_canvas_get_video_info(canvas, &ovi) && ovi.base_width &&
	    ovi.base_height && PreviewLayout(cx, cy, ovi.base_width, ovi.base_height, scale, x, y)) {
		/* The whole preview, in canvas coordinates: room around the canvas */
		const float left = (float)(-x / scale);
		const float top = (float)(-y / scale);
		gs_viewport_push();
		gs_projection_push();
		gs_ortho(left, left + (float)(cx / scale), top, top + (float)(cy / scale), -100.0f, 100.0f);
		gs_set_viewport(0, 0, (int)cx, (int)cy);

		gs_effect_t *solid = obs_get_base_effect(OBS_EFFECT_SOLID);
		gs_eparam_t *color = gs_effect_get_param_by_name(solid, "color");

		/* Sources reaching past the canvas: striped there, like OBS */
		{
			obs_source_t *source = obs_canvas_get_channel(canvas, 0);
			if (obs_scene_t *scene = obs_scene_from_source(source)) {
				OverflowDraw param = {(float)(6.0 / scale), left, top, (float)scale, color};
				while (gs_effect_loop(solid, "Solid"))
					obs_scene_enum_items(scene, DrawOverflowItem, &param);
				gs_set_scissor_rect(nullptr);
			}
			obs_source_release(source);
		}

		/* Black backdrop for the canvas area, like the OBS preview */
		vec4 black;
		vec4_set(&black, 0.0f, 0.0f, 0.0f, 1.0f);
		gs_effect_set_vec4(color, &black);
		gs_technique_t *tech = gs_effect_get_technique(solid, "Solid");
		gs_technique_begin(tech);
		gs_technique_begin_pass(tech, 0);
		gs_draw_sprite(nullptr, 0, ovi.base_width, ovi.base_height);
		gs_technique_end_pass(tech);
		gs_technique_end(tech);

		/* The canvas picture in its place */
		gs_viewport_push();
		gs_projection_push();
		gs_ortho(0.0f, (float)ovi.base_width, 0.0f, (float)ovi.base_height, -100.0f, 100.0f);
		gs_set_viewport((int)x, (int)y, (int)(ovi.base_width * scale), (int)(ovi.base_height * scale));
		obs_render_canvas_texture(canvas);
		gs_projection_pop();
		gs_viewport_pop();

		/* Frame and handles also outside the canvas */
		DrawSelection(canvas, (float)(1.0 / scale));

		/* Snap guides while dragging, two pixels wide */
		{
			std::lock_guard<std::mutex> lock(self->guideMutex);
			if (!self->guides.isEmpty()) {
				/* The colour of OBS' snap guides */
				vec4 cyan;
				vec4_set(&cyan, 0.0f, 1.0f, 1.0f, 0.8f);
				gs_effect_set_vec4(color, &cyan);
				const float px = (float)(1.0 / scale);
				while (gs_effect_loop(solid, "Solid")) {
					gs_render_start(true);
					for (const QLineF &l : self->guides) {
						const float x1 = (float)l.x1(), y1 = (float)l.y1();
						const float x2 = (float)l.x2(), y2 = (float)l.y2();
						if (std::abs(x1 - x2) < 0.01f)
							StripeQuad(x1 - px, y1, x1 + px, y1, x2 + px, y2, x2 - px, y2);
						else
							StripeQuad(x1, y1 - px, x2, y2 - px, x2, y2 + px, x1, y1 + px);
					}
					gs_render_stop(GS_TRIS);
				}
			}
		}
		gs_projection_pop();
		gs_viewport_pop();
	}
	obs_canvas_release(canvas);
}

/* ---- Mouse editing ---- */

obs_source_t *CanvasPreview::SceneSource() const
{
	obs_canvas_t *canvas = obs_weak_canvas_get_canvas(weakCanvas);
	obs_source_t *source = CanvasManager::CurrentScene(canvas);
	obs_canvas_release(canvas);
	if (source && !obs_scene_from_source(source)) {
		obs_source_release(source);
		return nullptr;
	}
	return source;
}

bool CanvasPreview::Mapping(float &scale, QPointF &origin, QSizeF &base) const
{
	obs_canvas_t *canvas = obs_weak_canvas_get_canvas(weakCanvas);
	obs_video_info ovi = {};
	const bool ok = canvas && obs_canvas_has_video(canvas) && obs_canvas_get_video_info(canvas, &ovi) &&
			ovi.base_width && ovi.base_height;
	obs_canvas_release(canvas);
	if (!ok)
		return false;

	base = QSizeF(ovi.base_width, ovi.base_height);
	double s, x, y;
	if (!PreviewLayout(width(), height(), base.width(), base.height(), s, x, y))
		return false;
	scale = (float)s;
	origin = QPointF(x, y);
	return scale > 0.0f;
}

QPointF CanvasPreview::ToCanvas(const QPointF &pos) const
{
	float scale;
	QPointF origin;
	QSizeF base;
	if (!Mapping(scale, origin, base))
		return QPointF(-1.0e9, -1.0e9);
	return (pos - origin) / scale;
}

struct HitTest {
	vec3 pos;
	obs_sceneitem_t *found = nullptr;
};

static bool HitTestItem(obs_scene_t *, obs_sceneitem_t *item, void *param)
{
	auto *hit = static_cast<HitTest *>(param);
	if (!obs_sceneitem_visible(item) || obs_sceneitem_locked(item))
		return true;

	matrix4 m, inv;
	obs_sceneitem_get_box_transform(item, &m);
	if (!matrix4_inv(&inv, &m))
		return true;
	vec3 local;
	vec3_transform(&local, &hit->pos, &inv);
	/* Later items are drawn on top: keep the last match */
	if (local.x >= 0.0f && local.x <= 1.0f && local.y >= 0.0f && local.y <= 1.0f)
		hit->found = item;
	return true;
}

obs_sceneitem_t *CanvasPreview::ItemAt(obs_scene_t *scene, const QPointF &canvasPos) const
{
	HitTest hit;
	vec3_set(&hit.pos, (float)canvasPos.x(), (float)canvasPos.y(), 0.0f);
	obs_scene_enum_items(scene, HitTestItem, &hit);
	return hit.found;
}

/* 1..4 if the position is on a corner handle of the item, else 0 */
int CanvasPreview::CornerAt(obs_sceneitem_t *item, const QPointF &canvasPos) const
{
	float scale;
	QPointF origin;
	QSizeF base;
	if (!item || !Mapping(scale, origin, base))
		return 0;

	vec3 c[4];
	ItemCorners(item, c);
	const double reach = (HandlePixels + 3.0) / scale;
	for (int i = 0; i < 4; i++) {
		if (std::abs(canvasPos.x() - c[i].x) <= reach && std::abs(canvasPos.y() - c[i].y) <= reach)
			return i + 1;
	}
	return 0;
}

static bool FindSelected(obs_scene_t *, obs_sceneitem_t *item, void *param)
{
	if (obs_sceneitem_selected(item) && obs_sceneitem_visible(item) && !obs_sceneitem_locked(item)) {
		*static_cast<obs_sceneitem_t **>(param) = item;
		return false;
	}
	return true;
}

static obs_sceneitem_t *SelectedSceneItem(obs_scene_t *scene)
{
	obs_sceneitem_t *item = nullptr;
	obs_scene_enum_items(scene, FindSelected, &item);
	return item;
}

void CanvasPreview::SelectOnly(obs_scene_t *scene, obs_sceneitem_t *selected)
{
	obs_scene_enum_items(
		scene,
		[](obs_scene_t *, obs_sceneitem_t *item, void *param) {
			obs_sceneitem_select(item, item == param);
			return true;
		},
		selected);
	emit ItemSelected(selected ? (qint64)obs_sceneitem_get_id(selected) : -1);
}

void CanvasPreview::UpdateCursor(const QPointF &canvasPos)
{
	obs_source_t *source = SceneSource();
	obs_scene_t *scene = obs_scene_from_source(source);
	Qt::CursorShape shape = Qt::ArrowCursor;
	if (scene) {
		obs_sceneitem_t *selected = SelectedSceneItem(scene);
		const int corner = CornerAt(selected, canvasPos);
		if (corner == 1 || corner == 4)
			shape = Qt::SizeFDiagCursor;
		else if (corner == 2 || corner == 3)
			shape = Qt::SizeBDiagCursor;
		else if (selected && ItemAt(scene, canvasPos) == selected)
			shape = Qt::SizeAllCursor;
	}
	obs_source_release(source);
	setCursor(shape);
}

void CanvasPreview::mousePressEvent(QMouseEvent *event)
{
	/* Right-click: select what is under the mouse, then the menu */
	if (event->button() == Qt::RightButton) {
		obs_source_t *source = SceneSource();
		if (obs_scene_t *scene = obs_scene_from_source(source))
			SelectOnly(scene, ItemAt(scene, ToCanvas(event->position())));
		obs_source_release(source);
		emit MenuRequested(event->globalPosition().toPoint());
		return;
	}
	if (event->button() != Qt::LeftButton) {
		QWidget::mousePressEvent(event);
		return;
	}

	obs_source_t *source = SceneSource();
	obs_scene_t *scene = obs_scene_from_source(source);
	if (!scene) {
		obs_source_release(source);
		return;
	}

	const QPointF pos = ToCanvas(event->position());
	obs_sceneitem_t *item = SelectedSceneItem(scene);
	const int corner = CornerAt(item, pos);
	if (corner) {
		dragMode = DragMode::Resize;
		dragCorner = corner - 1;
	} else {
		item = ItemAt(scene, pos);
		SelectOnly(scene, item);
		dragMode = item ? DragMode::Move : DragMode::None;
	}

	if (item && dragMode != DragMode::None) {
		dragItem = obs_sceneitem_get_id(item);
		dragStart = pos;

		vec2 v;
		obs_sceneitem_get_pos(item, &v);
		startPos = QPointF(v.x, v.y);
		obs_sceneitem_get_scale(item, &v);
		startScale = QPointF(v.x, v.y);
		obs_sceneitem_get_bounds(item, &v);
		startBounds = QPointF(v.x, v.y);

		matrix4 m;
		obs_sceneitem_get_box_transform(item, &m);
		matrix4_inv(&startInverse, &m);
		vec3 c[4];
		ItemCorners(item, c);
		const int fixed = 3 - dragCorner;
		fixedCanvas = QPointF(c[fixed].x, c[fixed].y);
	}
	obs_source_release(source);
}

void CanvasPreview::mouseMoveEvent(QMouseEvent *event)
{
	const QPointF pos = ToCanvas(event->position());
	if (dragMode == DragMode::None) {
		UpdateCursor(pos);
		return;
	}

	obs_source_t *source = SceneSource();
	obs_scene_t *scene = obs_scene_from_source(source);
	obs_sceneitem_t *item = scene ? obs_scene_find_sceneitem_by_id(scene, dragItem) : nullptr;
	float scale;
	QPointF origin;
	QSizeF base;
	if (!item || !Mapping(scale, origin, base)) {
		obs_source_release(source);
		return;
	}

	if (dragMode == DragMode::Move) {
		const QPointF delta = pos - dragStart;
		vec2 p = {(float)(startPos.x() + delta.x()), (float)(startPos.y() + delta.y())};
		obs_sceneitem_set_pos(item, &p);
		obs_sceneitem_force_update_transform(item);

		/* Snapping like OBS (its settings), not while Ctrl is held */
		const SnapSettings snap = ReadSnapSettings();
		if (snap.enabled && !(event->modifiers() & Qt::ControlModifier)) {
			const QPointF off =
				SnapOffset(scene, item, ItemRect(item), (float)(snap.distance / scale), snap.sources);
			p.x += (float)off.x();
			p.y += (float)off.y();
			obs_sceneitem_set_pos(item, &p);
		} else {
			SetGuides({});
		}
	} else {
		/* Scale around the opposite corner, in the item's own coordinates */
		const float unit[4][2] = {{0.0f, 0.0f}, {1.0f, 0.0f}, {0.0f, 1.0f}, {1.0f, 1.0f}};
		const float *cu = unit[dragCorner];
		const float *fu = unit[3 - dragCorner];
		/* The dragged corner snaps like in OBS (canvas edges, centre) */
		QPointF target = pos;
		const SnapSettings snap = ReadSnapSettings();
		if (snap.enabled && !(event->modifiers() & Qt::ControlModifier))
			target += SnapOffset(nullptr, item, QRectF(pos, pos), (float)(snap.distance / scale), false);
		else
			SetGuides({});
		vec3 mouse, local;
		vec3_set(&mouse, (float)target.x(), (float)target.y(), 0.0f);
		vec3_transform(&local, &mouse, &startInverse);

		float fx = (local.x - fu[0]) / (cu[0] - fu[0]);
		float fy = (local.y - fu[1]) / (cu[1] - fu[1]);
		/* Keep the aspect ratio unless Shift is held, like OBS */
		if (!(event->modifiers() & Qt::ShiftModifier))
			fx = fy = std::max(fx, fy);
		fx = std::max(fx, 0.02f);
		fy = std::max(fy, 0.02f);

		if (obs_sceneitem_get_bounds_type(item) != OBS_BOUNDS_NONE) {
			vec2 b = {(float)startBounds.x() * fx, (float)startBounds.y() * fy};
			obs_sceneitem_set_bounds(item, &b);
		} else {
			vec2 sc = {(float)startScale.x() * fx, (float)startScale.y() * fy};
			obs_sceneitem_set_scale(item, &sc);
		}
		vec2 p = {(float)startPos.x(), (float)startPos.y()};
		obs_sceneitem_set_pos(item, &p);
		obs_sceneitem_force_update_transform(item);

		/* Move it so that the opposite corner stays where it was */
		vec3 c[4];
		ItemCorners(item, c);
		const vec3 &fixedNow = c[3 - dragCorner];
		p.x += (float)fixedCanvas.x() - fixedNow.x;
		p.y += (float)fixedCanvas.y() - fixedNow.y;
		obs_sceneitem_set_pos(item, &p);
	}
	obs_sceneitem_force_update_transform(item);
	obs_source_release(source);
}

void CanvasPreview::SetGuides(const QVector<QLineF> &lines)
{
	std::lock_guard<std::mutex> lock(guideMutex);
	guides = lines;
}

QPointF CanvasPreview::SnapOffset(obs_scene_t *scene, obs_sceneitem_t *moving, const QRectF &box, float clampDist,
				  bool sources)
{
	float scale;
	QPointF origin;
	QSizeF base;
	if (!Mapping(scale, origin, base))
		return QPointF();
	const SnapSettings s = ReadSnapSettings();
	const double W = base.width(), H = base.height();
	double ox = 0, oy = 0;
	QVector<QLineF> lines;

	if (s.screen) {
		if (TryEdgeSnap(box.left(), 0, clampDist, ox))
			lines.append(QLineF(0, 0, 0, H));
		if (TryEdgeSnap(box.right(), W, clampDist, ox))
			lines.append(QLineF(W, 0, W, H));
		if (TryEdgeSnap(box.top(), 0, clampDist, oy))
			lines.append(QLineF(0, 0, W, 0));
		if (TryEdgeSnap(box.bottom(), H, clampDist, oy))
			lines.append(QLineF(0, H, W, H));
	}
	if (s.center) {
		if (std::fabs(W - box.width()) > clampDist && std::fabs(W / 2 - box.center().x()) < clampDist) {
			ox = W / 2 - box.center().x();
			lines.append(QLineF(W / 2, 0, W / 2, H));
		}
		if (std::fabs(H - box.height()) > clampDist && std::fabs(H / 2 - box.center().y()) < clampDist) {
			oy = H / 2 - box.center().y();
			lines.append(QLineF(0, H / 2, W, H / 2));
		}
	}

	QPointF result(ox, oy);
	if (sources && scene) {
		QVector<QLineF> sourceLines;
		SourceSnap d{moving, box, clampDist, QPointF(ox, oy), &sourceLines, base};
		obs_scene_enum_items(scene, SnapToSource, &d);
		/* As in OBS: a snap to another source wins over the canvas */
		if (std::fabs(d.offset.x()) > 1e-4 || std::fabs(d.offset.y()) > 1e-4) {
			result = d.offset;
			lines += sourceLines;
		}
	}
	SetGuides(lines);
	return result;
}

void CanvasPreview::mouseReleaseEvent(QMouseEvent *event)
{
	if (event->button() == Qt::LeftButton && dragMode != DragMode::None) {
		SetGuides({});
		dragMode = DragMode::None;
		dragItem = -1;
		UpdateCursor(ToCanvas(event->position()));
	}
	QWidget::mouseReleaseEvent(event);
}

void CanvasPreview::keyPressEvent(QKeyEvent *event)
{
	float dx = 0.0f, dy = 0.0f;
	const float step = (event->modifiers() & Qt::ShiftModifier) ? 10.0f : 1.0f;
	switch (event->key()) {
	case Qt::Key_Left:
		dx = -step;
		break;
	case Qt::Key_Right:
		dx = step;
		break;
	case Qt::Key_Up:
		dy = -step;
		break;
	case Qt::Key_Down:
		dy = step;
		break;
	case Qt::Key_Delete:
		emit RemoveRequested();
		return;
	case Qt::Key_F2:
		emit RenameRequested();
		return;
	default:
		QWidget::keyPressEvent(event);
		return;
	}

	obs_source_t *source = SceneSource();
	if (obs_scene_t *scene = obs_scene_from_source(source)) {
		if (obs_sceneitem_t *item = SelectedSceneItem(scene)) {
			vec2 p;
			obs_sceneitem_get_pos(item, &p);
			p.x += dx;
			p.y += dy;
			obs_sceneitem_set_pos(item, &p);
		}
	}
	obs_source_release(source);
}

/* ------------------------------------------------------------------------- */
/* Dock                                                                      */

static QToolButton *SmallButton(const QString &text, const QString &tip, QWidget *parent)
{
	auto *b = new QToolButton(parent);
	b->setText(text);
	b->setToolTip(tip);
	b->setToolButtonStyle(Qt::ToolButtonTextOnly);
	b->setMinimumWidth(28);
	return b;
}

static QToolButton *IconButton(const char *icon, const QString &tip, QWidget *parent)
{
	auto *b = new QToolButton(parent);
	b->setIcon(PluginIcon(icon));
	b->setIconSize(QSize(18, 18));
	b->setToolTip(tip);
	b->setAutoRaise(true);
	return b;
}

/* ---- Source rows like the OBS sources dock ---- */

QWidget *CanvasDock::CreateSourceRow(obs_sceneitem_t *sceneItem, QWidget *parent)
{
	/* Built like a row of the OBS sources dock: icon, name, eye, lock */
	obs_source_t *source = obs_sceneitem_get_source(sceneItem);
	const int64_t id = obs_sceneitem_get_id(sceneItem);
	const bool visibleNow = obs_sceneitem_visible(sceneItem);

	auto *row = new SourceTreeItem(parent);
	row->setAttribute(Qt::WA_TranslucentBackground);
	auto *layout = new QHBoxLayout(row);
	layout->setContentsMargins(0, 0, 0, 0);
	layout->setSpacing(0);

	const ObsStyle::SourceRowMetrics metrics = ObsStyle::SourceRow();
	row->setProperty("rowHeight", metrics.height);

	auto *icon = new QLabel(row);
	icon->setPixmap(ObsStyle::SourceIcon(source).pixmap(metrics.iconSize, metrics.iconSize));
	icon->setStyleSheet(QStringLiteral("background: none"));
	icon->setAttribute(Qt::WA_TransparentForMouseEvents);
	ObsStyle::AddClass(icon, QStringLiteral("source-icon"));
	layout->addWidget(icon);
	layout->addSpacing(2);

	auto *name = new QLabel(Str(obs_source_get_name(source)), row);
	name->setFont(metrics.font);
	name->setAttribute(Qt::WA_TransparentForMouseEvents);
	name->setAttribute(Qt::WA_TranslucentBackground);
	name->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
	if (!visibleNow)
		ObsStyle::AddClass(name, QStringLiteral("text-muted"));
	layout->addWidget(name, 1);

	auto *vis = new QCheckBox(row);
	ObsStyle::AddClass(vis, QStringLiteral("checkbox-icon"));
	ObsStyle::AddClass(vis, QStringLiteral("indicator-visibility"));
	vis->setChecked(visibleNow);
	vis->setToolTip(T("Canvas.VisibleTip"));
	vis->setSizePolicy(QSizePolicy::Maximum, QSizePolicy::Preferred);

	auto *lock = new QCheckBox(row);
	ObsStyle::AddClass(lock, QStringLiteral("checkbox-icon"));
	ObsStyle::AddClass(lock, QStringLiteral("indicator-lock"));
	lock->setChecked(obs_sceneitem_locked(sceneItem));
	lock->setToolTip(T("Canvas.LockTip"));
	lock->setSizePolicy(QSizePolicy::Maximum, QSizePolicy::Preferred);

	layout->addWidget(vis);
	layout->addWidget(lock);

	connect(vis, &QCheckBox::toggled, this, [this, id](bool checked) {
		if (obs_scene_t *scene = CurrentScene())
			if (obs_sceneitem_t *item = obs_scene_find_sceneitem_by_id(scene, id))
				obs_sceneitem_set_visible(item, checked);
	});
	connect(lock, &QCheckBox::toggled, this, [this, id](bool checked) {
		if (obs_scene_t *scene = CurrentScene())
			if (obs_sceneitem_t *item = obs_scene_find_sceneitem_by_id(scene, id))
				obs_sceneitem_set_locked(item, checked);
	});
	return row;
}

CanvasDock::CanvasDock(obs_canvas_t *canvas, QWidget *parent)
	: QWidget(parent),
	  uuid(Str(obs_canvas_get_uuid(canvas))),
	  weakCanvas(obs_canvas_get_weak_canvas(canvas))
{
	auto *layout = new QVBoxLayout(this);
	layout->setContentsMargins(4, 4, 4, 4);

	auto *splitter = new QSplitter(Qt::Vertical, this);
	layout->addWidget(splitter, 1);

	preview = new CanvasPreview(canvas, splitter);
	splitter->addWidget(preview);

	/* Scenes: folders and colours like the DragonCast scenes dock */
	auto *scenesWidget = new QWidget(splitter);
	auto *scenesLayout = new QVBoxLayout(scenesWidget);
	scenesLayout->setContentsMargins(0, 0, 0, 0);
	scenesLayout->addWidget(new QLabel(T("Canvas.Scenes"), scenesWidget));
	sceneTree = new SceneTree(scenesWidget);
	if (const CanvasInfo *info = CanvasManager::Instance()->Find(uuid))
		sceneTree->SetModel(info->sceneTree);
	scenesLayout->addWidget(sceneTree, 1);
	auto *sceneButtons = new QHBoxLayout();
	auto *addScene = IconButton("icons/scene-add.svg", T("SceneTree.AddScene"), scenesWidget);
	auto *addFolder = IconButton("icons/folder-add.svg", T("SceneTree.AddFolder"), scenesWidget);
	auto *removeScene = IconButton("icons/remove.svg", T("SceneTree.Remove"), scenesWidget);
	auto *renameScene = IconButton("icons/rename.svg", T("Canvas.Rename"), scenesWidget);
	auto *sceneColor = IconButton("icons/palette.svg", T("SceneTree.Color"), scenesWidget);
	sceneColor->setPopupMode(QToolButton::InstantPopup);
	/* No menu arrow next to the icon */
	sceneColor->setStyleSheet(QStringLiteral("QToolButton::menu-indicator { image: none; width: 0px; }"));
	auto *sceneColorMenu = new QMenu(sceneColor);
	sceneColor->setMenu(sceneColorMenu);
	for (QToolButton *b : {addScene, addFolder, removeScene, renameScene, sceneColor})
		sceneButtons->addWidget(b);
	sceneButtons->addStretch(1);
	scenesLayout->addLayout(sceneButtons);
	splitter->addWidget(scenesWidget);

	/* Sources */
	auto *sourcesWidget = new QWidget(splitter);
	auto *sourcesLayout = new QVBoxLayout(sourcesWidget);
	sourcesLayout->setContentsMargins(0, 0, 0, 0);
	sourcesLayout->addWidget(new QLabel(T("Canvas.Sources"), sourcesWidget));
	sourceList = new QListWidget(sourcesWidget);
	sourceList->setContextMenuPolicy(Qt::CustomContextMenu);
	/* Order by drag and drop, like the OBS sources dock */
	sourceList->setDragDropMode(QAbstractItemView::InternalMove);
	sourceList->setDefaultDropAction(Qt::MoveAction);
	sourceList->setSpacing(0);
	/* Like the OBS sources list (a QListView): the padding sits on the rows */
	sourceList->setStyleSheet(QStringLiteral("QListWidget::item { padding: 0px; }"));
	sourceList->setIconSize(QSize(16, 16));
	sourcesLayout->addWidget(sourceList, 1);
	/* Same toolbar as the OBS sources dock; icons come from the OBS theme */
	auto *sourceBar = new QToolBar(sourcesWidget);
	sourceBar->setIconSize(QSize(16, 16));
	sourceBar->setFloatable(false);
	sourceBar->setMovable(false);
	QAction *addAction = sourceBar->addAction(PluginIcon("icons/scene-add.svg"), T("Canvas.AddSource"));
	QAction *removeAction = sourceBar->addAction(PluginIcon("icons/remove.svg"), T("Canvas.RemoveSource"));
	sourceBar->addSeparator();
	QAction *propsAction = sourceBar->addAction(PluginIcon("icons/layout-settings.svg"), T("Canvas.Properties"));
	sourceBar->addSeparator();
	QAction *upAction = sourceBar->addAction(T("Canvas.MoveUp"));
	QAction *downAction = sourceBar->addAction(T("Canvas.MoveDown"));
	const std::pair<QAction *, const char *> classes[] = {{addAction, "icon-plus"},
							      {removeAction, "icon-trash"},
							      {propsAction, "icon-gear"},
							      {upAction, "icon-up"},
							      {downAction, "icon-down"}};
	for (const auto &c : classes) {
		c.first->setToolTip(c.first->text());
		if (QWidget *w = sourceBar->widgetForAction(c.first))
			ObsStyle::AddClass(w, QString::fromLatin1(c.second));
	}
	addSourceButton = qobject_cast<QToolButton *>(sourceBar->widgetForAction(addAction));
	sourcesLayout->addWidget(sourceBar);
	splitter->addWidget(sourcesWidget);

	splitter->setChildrenCollapsible(false);
	splitter->setStretchFactor(0, 5);
	splitter->setStretchFactor(1, 1);
	splitter->setStretchFactor(2, 2);
	splitter->setSizes({500, 120, 220});

	connect(addScene, &QToolButton::clicked, this, &CanvasDock::AddScene);
	connect(addFolder, &QToolButton::clicked, sceneTree, &SceneTree::AddFolder);
	connect(removeScene, &QToolButton::clicked, sceneTree, &SceneTree::RemoveSelected);
	connect(renameScene, &QToolButton::clicked, sceneTree, &SceneTree::RenameSelected);
	connect(sceneColorMenu, &QMenu::aboutToShow, this, [this, sceneColorMenu]() {
		sceneColorMenu->clear();
		sceneTree->FillColorMenu(sceneColorMenu);
	});
	connect(sceneTree, &SceneTree::SceneActivated, this, &CanvasDock::SceneSelected);
	connect(sceneTree, &SceneTree::ExtendSceneMenu, this, &CanvasDock::FillLinkMenu);
	connect(CanvasManager::Instance(), &CanvasManager::LinksChanged, this, [this](const QString &changed) {
		if (changed == uuid)
			RefreshScenes();
	});
	connect(sceneTree, &SceneTree::AddSceneRequested, this, &CanvasDock::AddScene);
	connect(sceneTree, &SceneTree::RenameSceneRequested, this, &CanvasDock::RenameScene);
	connect(sceneTree, &SceneTree::RemoveSceneRequested, this, &CanvasDock::RemoveScene);
	connect(sceneTree, &SceneTree::ModelChanged, this,
		[this]() { CanvasManager::Instance()->SetSceneTree(uuid, sceneTree->Model()); });
	/* Selection is shared between the source list and the preview */
	connect(sourceList, &QListWidget::currentItemChanged, this, [this]() { SelectInScene(); });
	connect(preview, &CanvasPreview::ItemSelected, this, &CanvasDock::PreviewSelected);
	connect(preview, &CanvasPreview::MenuRequested, this, &CanvasDock::ShowContextMenu);

	/* The keys of OBS' menu, while the preview or the source list has the focus */
	auto shortcut = [this](const QKeySequence &keys, std::function<void(obs_sceneitem_t *)> fn) {
		auto *sc = new QShortcut(keys, this);
		sc->setContext(Qt::WidgetWithChildrenShortcut);
		connect(sc, &QShortcut::activated, this, [this, fn]() {
			if (obs_sceneitem_t *item = SelectedItem())
				fn(item);
		});
	};
	shortcut(QKeySequence(Qt::Key_Delete), [this](obs_sceneitem_t *) { RemoveSource(); });
	shortcut(QKeySequence(Qt::Key_F2), [this](obs_sceneitem_t *it) { RenameSource(obs_sceneitem_get_source(it)); });
	shortcut(QKeySequence(QStringLiteral("Ctrl+E")),
		 [](obs_sceneitem_t *it) { obs_frontend_open_sceneitem_edit_transform(it); });
	shortcut(QKeySequence(QStringLiteral("Ctrl+F")),
		 [this](obs_sceneitem_t *) { FitSource(OBS_BOUNDS_SCALE_INNER); });
	shortcut(QKeySequence(QStringLiteral("Ctrl+S")), [this](obs_sceneitem_t *) { FitSource(OBS_BOUNDS_STRETCH); });
	shortcut(QKeySequence(QStringLiteral("Ctrl+D")), [this](obs_sceneitem_t *it) {
		obs_canvas_t *canvas = Canvas();
		CenterItem(canvas, it, true, true);
		obs_canvas_release(canvas);
	});
	connect(preview, &CanvasPreview::RemoveRequested, this, &CanvasDock::RemoveSource);
	connect(preview, &CanvasPreview::RenameRequested, this, [this]() {
		if (obs_sceneitem_t *item = SelectedItem())
			RenameSource(obs_sceneitem_get_source(item));
	});

	connect(addAction, &QAction::triggered, this, &CanvasDock::OpenAddSource);
	connect(removeAction, &QAction::triggered, this, &CanvasDock::RemoveSource);
	connect(propsAction, &QAction::triggered, this, [this]() {
		if (obs_sceneitem_t *item = SelectedItem())
			obs_frontend_open_source_properties(obs_sceneitem_get_source(item));
	});
	connect(upAction, &QAction::triggered, this, [this]() { MoveSource(OBS_ORDER_MOVE_UP); });
	connect(downAction, &QAction::triggered, this, [this]() { MoveSource(OBS_ORDER_MOVE_DOWN); });
	connect(sourceList, &QListWidget::itemDoubleClicked, this, [this](QListWidgetItem *) {
		if (obs_sceneitem_t *item = SelectedItem())
			obs_frontend_open_source_properties(obs_sceneitem_get_source(item));
	});
	connect(sourceList->model(), &QAbstractItemModel::rowsMoved, this, &CanvasDock::SourceOrderChanged,
		Qt::QueuedConnection);
	connect(sourceList, &QListWidget::customContextMenuRequested, this, &CanvasDock::ShowSourceMenu);
	/* F2 renames, like in OBS */
	auto *renameKey = new QShortcut(QKeySequence(Qt::Key_F2), sourceList, nullptr, nullptr, Qt::WidgetShortcut);
	connect(renameKey, &QShortcut::activated, this, [this]() {
		if (obs_sceneitem_t *item = SelectedItem())
			RenameSource(obs_sceneitem_get_source(item));
	});

	signal_handler_t *sh = obs_canvas_get_signal_handler(canvas);
	signal_handler_connect(sh, "source_add", OnCanvasSignal, this);
	signal_handler_connect(sh, "source_remove", OnCanvasSignal, this);
	signal_handler_connect(sh, "source_rename", OnCanvasSignal, this);
	signal_handler_connect(sh, "channel_change", OnCanvasSignal, this);

	RefreshScenes();
}

CanvasDock::~CanvasDock()
{
	StopRedirect();
	WatchScene(nullptr);
	if (obs_canvas_t *canvas = obs_weak_canvas_get_canvas(weakCanvas)) {
		signal_handler_t *sh = obs_canvas_get_signal_handler(canvas);
		signal_handler_disconnect(sh, "source_add", OnCanvasSignal, this);
		signal_handler_disconnect(sh, "source_remove", OnCanvasSignal, this);
		signal_handler_disconnect(sh, "source_rename", OnCanvasSignal, this);
		signal_handler_disconnect(sh, "channel_change", OnCanvasSignal, this);
		obs_canvas_release(canvas);
	}
	obs_weak_canvas_release(weakCanvas);
}

obs_canvas_t *CanvasDock::Canvas() const
{
	obs_canvas_t *canvas = obs_weak_canvas_get_canvas(weakCanvas);
	if (canvas && obs_canvas_removed(canvas)) {
		obs_canvas_release(canvas);
		return nullptr;
	}
	return canvas;
}

void CanvasDock::OnCanvasSignal(void *data, calldata_t *)
{
	QPointer<CanvasDock> self = static_cast<CanvasDock *>(data);
	QMetaObject::invokeMethod(
		self.data(),
		[self]() {
			if (self)
				self->RefreshScenes();
		},
		Qt::QueuedConnection);
}

void CanvasDock::OnSceneSignal(void *data, calldata_t *)
{
	auto *self = static_cast<CanvasDock *>(data);
	QMetaObject::invokeMethod(self, &CanvasDock::RefreshSources, Qt::QueuedConnection);
}

/* ---- Scenes ---- */

static bool CollectScenes(void *param, obs_source_t *scene)
{
	static_cast<QList<SceneEntry> *>(param)->append(
		{Str(obs_source_get_uuid(scene)), Str(obs_source_get_name(scene))});
	return true;
}

QList<SceneEntry> CanvasDock::MainScenes()
{
	QList<SceneEntry> list;
	obs_frontend_source_list scenes = {};
	obs_frontend_get_scenes(&scenes);
	for (size_t i = 0; i < scenes.sources.num; i++)
		list.append({Str(obs_source_get_uuid(scenes.sources.array[i])),
			     Str(obs_source_get_name(scenes.sources.array[i])), QString()});
	obs_frontend_source_list_free(&scenes);
	return list;
}

void CanvasDock::FillLinkMenu(QMenu *menu, const QString &sceneUuid)
{
	QMenu *links = menu->addMenu(T("Link.Menu"));
	links->setToolTipsVisible(true);
	links->setToolTip(T("Link.Tip"));
	const CanvasInfo *info = CanvasManager::Instance()->Find(uuid);
	bool any = false;
	for (const SceneEntry &main : MainScenes()) {
		QAction *action = links->addAction(main.name);
		action->setCheckable(true);
		const bool linked = info && info->links.value(main.uuid) == sceneUuid;
		action->setChecked(linked);
		any = any || linked;
		const QString mainUuid = main.uuid;
		connect(action, &QAction::toggled, this, [this, mainUuid, sceneUuid](bool on) {
			CanvasManager::Instance()->SetLink(uuid, mainUuid, on ? sceneUuid : QString());
		});
	}
	if (any) {
		links->addSeparator();
		links->addAction(T("Link.Clear"), this, [this, sceneUuid]() {
			const CanvasInfo *current = CanvasManager::Instance()->Find(uuid);
			if (!current)
				return;
			const QHash<QString, QString> all = current->links;
			for (auto it = all.cbegin(); it != all.cend(); ++it)
				if (it.value() == sceneUuid)
					CanvasManager::Instance()->SetLink(uuid, it.key(), QString());
		});
	}
}

void CanvasDock::RefreshScenes()
{
	obs_canvas_t *canvas = Canvas();
	if (!canvas)
		return;

	QList<SceneEntry> scenes;
	obs_canvas_enum_scenes(canvas, CollectScenes, &scenes);

	/* Show which OBS scenes a canvas scene is coupled with */
	QHash<QString, QString> mainNames;
	for (const SceneEntry &main : MainScenes())
		mainNames.insert(main.uuid, main.name);
	if (const CanvasInfo *info = CanvasManager::Instance()->Find(uuid)) {
		for (SceneEntry &scene : scenes) {
			QStringList linked;
			for (auto it = info->links.cbegin(); it != info->links.cend(); ++it)
				if (it.value() == scene.uuid && mainNames.contains(it.key()))
					linked << mainNames.value(it.key());
			linked.sort();
			scene.note = linked.join(QStringLiteral(", "));
		}
	}

	obs_source_t *current = CanvasManager::CurrentScene(canvas);
	const QString currentUuid = current ? Str(obs_source_get_uuid(current)) : QString();
	obs_source_release(current);
	obs_canvas_release(canvas);

	sceneTree->SetScenes(scenes, currentUuid);
	RefreshSources();
}

obs_source_t *CanvasDock::FindScene(const QString &sceneUuid) const
{
	obs_canvas_t *canvas = Canvas();
	if (!canvas)
		return nullptr;
	struct Find {
		QByteArray uuid;
		obs_source_t *found = nullptr;
	} find{sceneUuid.toUtf8()};
	obs_canvas_enum_scenes(
		canvas,
		[](void *param, obs_source_t *src) {
			auto *f = static_cast<Find *>(param);
			if (f->uuid == obs_source_get_uuid(src)) {
				f->found = obs_source_get_ref(src);
				return false;
			}
			return true;
		},
		&find);
	obs_canvas_release(canvas);
	return find.found;
}

obs_scene_t *CanvasDock::CurrentScene() const
{
	return watchedScene ? obs_scene_from_source(watchedScene) : nullptr;
}

void CanvasDock::WatchScene(obs_source_t *sceneSource)
{
	if (watchedScene == sceneSource)
		return;

	if (watchedScene) {
		signal_handler_t *sh = obs_source_get_signal_handler(watchedScene);
		for (const char *sig : {"item_add", "item_remove", "reorder", "refresh", "item_visible", "item_locked"})
			signal_handler_disconnect(sh, sig, OnSceneSignal, this);
		obs_source_release(watchedScene);
		watchedScene = nullptr;
	}

	if (sceneSource) {
		watchedScene = obs_source_get_ref(sceneSource);
		signal_handler_t *sh = obs_source_get_signal_handler(watchedScene);
		for (const char *sig : {"item_add", "item_remove", "reorder", "refresh", "item_visible", "item_locked"})
			signal_handler_connect(sh, sig, OnSceneSignal, this);
	}
}

void CanvasDock::SceneSelected(const QString &sceneUuid)
{
	obs_canvas_t *canvas = Canvas();
	obs_source_t *scene = FindScene(sceneUuid);
	if (canvas && scene)
		CanvasManager::Instance()->SwitchScene(uuid, scene);
	obs_source_release(scene);
	obs_canvas_release(canvas);
	RefreshSources();
}

static bool NameTaken(obs_canvas_t *canvas, const QString &name)
{
	obs_source_t *existing = obs_canvas_get_source_by_name(canvas, name.toUtf8().constData());
	if (!existing)
		existing = obs_get_source_by_name(name.toUtf8().constData());
	obs_source_release(existing);
	return existing != nullptr;
}

void CanvasDock::AddScene()
{
	obs_canvas_t *canvas = Canvas();
	if (!canvas)
		return;

	QString name = T("Canvas.DefaultScene");
	for (int i = 2; NameTaken(canvas, name); i++)
		name = T("Canvas.DefaultScene") + QStringLiteral(" %1").arg(i);

	NewSceneDialog dialog(name, sceneTree->Folders(), sceneTree->CurrentFolderId(), MainScenes(), this);
	if (dialog.exec() == QDialog::Accepted && !dialog.Name().isEmpty()) {
		name = dialog.Name();
		if (NameTaken(canvas, name)) {
			QMessageBox::warning(this, T("Canvas.AddScene"), T("Canvas.NameExists"));
		} else if (obs_scene_t *scene = obs_canvas_scene_create(canvas, name.toUtf8().constData())) {
			const QString sceneUuid = Str(obs_source_get_uuid(obs_scene_get_source(scene)));
			sceneTree->AssignToFolder(sceneUuid, dialog.FolderId());
			if (!dialog.LinkedScene().isEmpty())
				CanvasManager::Instance()->SetLink(uuid, dialog.LinkedScene(), sceneUuid);
			CanvasManager::Instance()->FinishTransition(uuid);
			obs_canvas_set_channel(canvas, 0, obs_scene_get_source(scene));
			CanvasManager::Instance()->SetActiveScene(uuid, name);
			obs_scene_release(scene);
		}
	}
	obs_canvas_release(canvas);
	RefreshScenes();
}

void CanvasDock::RemoveScene(const QString &sceneUuid)
{
	obs_canvas_t *canvas = Canvas();
	obs_source_t *scene = FindScene(sceneUuid);
	if (!canvas || !scene) {
		obs_source_release(scene);
		obs_canvas_release(canvas);
		return;
	}

	const QString name = Str(obs_source_get_name(scene));
	if (AskYesNo(this, T("Canvas.RemoveScene"), T("Canvas.RemoveSceneText").arg(name))) {
		/* A running transition would still hold the scene */
		CanvasManager::Instance()->FinishTransition(uuid);
		obs_source_t *current = obs_canvas_get_channel(canvas, 0);
		if (current == scene) {
			WatchScene(nullptr);
			obs_canvas_set_channel(canvas, 0, nullptr);
		}
		obs_source_release(current);
		obs_source_remove(scene);

		/* Select another scene so the canvas does not stay empty */
		current = obs_canvas_get_channel(canvas, 0);
		if (!current) {
			obs_canvas_enum_scenes(
				canvas,
				[](void *param, obs_source_t *src) {
					obs_canvas_set_channel(static_cast<obs_canvas_t *>(param), 0, src);
					return false;
				},
				canvas);
		}
		obs_source_release(current);
	}
	obs_source_release(scene);
	obs_canvas_release(canvas);
	RefreshScenes();
}

void CanvasDock::RenameScene(const QString &sceneUuid)
{
	obs_canvas_t *canvas = Canvas();
	obs_source_t *scene = FindScene(sceneUuid);
	if (!canvas || !scene) {
		obs_source_release(scene);
		obs_canvas_release(canvas);
		return;
	}

	bool ok = false;
	const QString oldName = Str(obs_source_get_name(scene));
	const QString name =
		QInputDialog::getText(this, T("Canvas.Rename"), T("Canvas.SceneName"), QLineEdit::Normal, oldName, &ok)
			.trimmed();
	if (ok && !name.isEmpty() && name != oldName) {
		if (NameTaken(canvas, name))
			QMessageBox::warning(this, T("Canvas.Rename"), T("Canvas.NameExists"));
		else
			obs_source_set_name(scene, name.toUtf8().constData());
	}
	obs_source_release(scene);
	obs_canvas_release(canvas);
	RefreshScenes();
}

/* ---- Sources ---- */

static bool CollectItems(obs_scene_t *, obs_sceneitem_t *item, void *param)
{
	static_cast<std::vector<obs_sceneitem_t *> *>(param)->push_back(item);
	return true;
}

void CanvasDock::RefreshSources()
{
	obs_canvas_t *canvas = Canvas();
	obs_source_t *current = CanvasManager::CurrentScene(canvas);
	obs_canvas_release(canvas);
	WatchScene(current);
	obs_source_release(current);

	const int64_t selectedId =
		sourceList->currentItem() ? sourceList->currentItem()->data(Qt::UserRole).toLongLong() : -1;

	updating = true;
	sourceList->clear();
	addSourceButton->setEnabled(watchedScene != nullptr);

	if (obs_scene_t *scene = CurrentScene()) {
		std::vector<obs_sceneitem_t *> items;
		obs_scene_enum_items(scene, CollectItems, &items);
		/* Topmost source first, like in OBS */
		for (auto it = items.rbegin(); it != items.rend(); ++it) {
			obs_sceneitem_t *sceneItem = *it;
			auto *item = new QListWidgetItem(sourceList);
			item->setData(Qt::UserRole, (qlonglong)obs_sceneitem_get_id(sceneItem));
			QWidget *row = CreateSourceRow(sceneItem, sourceList);
			/* Height from the OBS theme rules for SourceTreeItem */
			row->ensurePolished();
			/* The measured OBS distance already includes the 1 px item border
			 * that the theme adds above and below every row */
			item->setSizeHint(
				QSize(row->sizeHint().width(), std::max(16, row->property("rowHeight").toInt() - 2)));
			sourceList->setItemWidget(item, row);
			if (obs_sceneitem_selected(sceneItem) ||
			    (selectedId >= 0 && obs_sceneitem_get_id(sceneItem) == selectedId))
				sourceList->setCurrentItem(item);
		}
	}
	updating = false;
}

static void SelectOnlyItem(obs_scene_t *scene, obs_sceneitem_t *selected)
{
	obs_scene_enum_items(
		scene,
		[](obs_scene_t *, obs_sceneitem_t *item, void *param) {
			obs_sceneitem_select(item, item == param);
			return true;
		},
		selected);
}

void CanvasDock::SourceOrderChanged()
{
	/* The list shows the topmost source first */
	obs_scene_t *scene = CurrentScene();
	if (!scene)
		return;
	const int count = sourceList->count();
	for (int i = 0; i < count; i++) {
		obs_sceneitem_t *item =
			obs_scene_find_sceneitem_by_id(scene, sourceList->item(i)->data(Qt::UserRole).toLongLong());
		if (item)
			obs_sceneitem_set_order_position(item, count - 1 - i);
	}
	/* Moved rows lose their widgets: rebuild the list */
	QMetaObject::invokeMethod(this, &CanvasDock::RefreshSources, Qt::QueuedConnection);
}

void CanvasDock::SelectInScene()
{
	if (updating)
		return;
	obs_scene_t *scene = CurrentScene();
	if (!scene)
		return;
	obs_sceneitem_t *selected = SelectedItem();
	obs_scene_enum_items(
		scene,
		[](obs_scene_t *, obs_sceneitem_t *item, void *param) {
			obs_sceneitem_select(item, item == param);
			return true;
		},
		selected);
}

void CanvasDock::PreviewSelected(qint64 id)
{
	updating = true;
	sourceList->setCurrentItem(nullptr);
	for (int i = 0; i < sourceList->count(); i++) {
		if (sourceList->item(i)->data(Qt::UserRole).toLongLong() == id) {
			sourceList->setCurrentItem(sourceList->item(i));
			break;
		}
	}
	updating = false;
}

obs_sceneitem_t *CanvasDock::SelectedItem() const
{
	obs_scene_t *scene = CurrentScene();
	QListWidgetItem *item = sourceList->currentItem();
	if (!scene || !item)
		return nullptr;
	return obs_scene_find_sceneitem_by_id(scene, item->data(Qt::UserRole).toLongLong());
}

void CanvasDock::SourceItemChanged(QListWidgetItem *item)
{
	if (updating || !CurrentScene())
		return;
	obs_sceneitem_t *sceneItem =
		obs_scene_find_sceneitem_by_id(CurrentScene(), item->data(Qt::UserRole).toLongLong());
	if (sceneItem)
		obs_sceneitem_set_visible(sceneItem, item->checkState() == Qt::Checked);
}

struct InputType {
	QString id;
	QString name;
};

void CanvasDock::FillAddMenu(QMenu *menu)
{
	menu->clear();

	/* New source: all input types OBS offers */
	std::vector<InputType> types;
	const char *id = nullptr;
	for (size_t i = 0; obs_enum_input_types(i, &id); i++) {
		const uint32_t flags = obs_get_source_output_flags(id);
		if (flags & (OBS_SOURCE_CAP_DISABLED | OBS_SOURCE_DEPRECATED))
			continue;
		const char *name = obs_source_get_display_name(id);
		if (!name || !*name)
			continue;
		types.push_back({Str(id), Str(name)});
	}
	std::sort(types.begin(), types.end(), [](const InputType &a, const InputType &b) {
		return QString::localeAwareCompare(a.name, b.name) < 0;
	});
	for (const InputType &type : types) {
		const QString typeId = type.id;
		menu->addAction(type.name, this, [this, typeId]() { AddNewSource(typeId); });
	}

	menu->addSeparator();

	/* Existing sources, so the same camera or game capture can be used */
	QMenu *existing = menu->addMenu(T("Canvas.ExistingSource"));
	struct Entry {
		QString name;
		QString uuid;
	};
	std::vector<Entry> sources;
	obs_enum_sources(
		[](void *param, obs_source_t *src) {
			static_cast<std::vector<Entry> *>(param)->push_back(
				{Str(obs_source_get_name(src)), Str(obs_source_get_uuid(src))});
			return true;
		},
		&sources);
	std::sort(sources.begin(), sources.end(),
		  [](const Entry &a, const Entry &b) { return QString::localeAwareCompare(a.name, b.name) < 0; });
	for (const Entry &e : sources) {
		const QString sourceUuid = e.uuid;
		existing->addAction(e.name, this, [this, sourceUuid]() {
			obs_source_t *src = obs_get_source_by_uuid(sourceUuid.toUtf8().constData());
			AddExistingSource(src);
			obs_source_release(src);
		});
	}
	existing->setEnabled(!sources.empty());

	/* Scenes of the main canvas, e.g. to reuse a complete layout */
	QMenu *mainScenes = menu->addMenu(T("Canvas.MainScene"));
	obs_frontend_source_list scenes = {};
	obs_frontend_get_scenes(&scenes);
	for (size_t i = 0; i < scenes.sources.num; i++) {
		obs_source_t *src = scenes.sources.array[i];
		const QString sourceUuid = Str(obs_source_get_uuid(src));
		mainScenes->addAction(Str(obs_source_get_name(src)), this, [this, sourceUuid]() {
			obs_source_t *s = obs_get_source_by_uuid(sourceUuid.toUtf8().constData());
			AddExistingSource(s);
			obs_source_release(s);
		});
	}
	mainScenes->setEnabled(scenes.sources.num > 0);
	obs_frontend_source_list_free(&scenes);
}

/* The main scene OBS's own docks work on */
static obs_source_t *EditedMainScene()
{
	return obs_frontend_preview_program_mode_active() ? obs_frontend_get_current_preview_scene()
							  : obs_frontend_get_current_scene();
}

/* "+" opens the add source dialog of OBS itself. That dialog always adds to
 * the current main scene. Existing sources and scenes are therefore added here
 * instead (AddExistingDirectly). For new sources this dock watches the main
 * scenes while the dialog is open: a newly added item is hidden at once (so it
 * never shows on stream) and then moved into the current scene of this canvas. */
void CanvasDock::OpenAddSource()
{
	auto *mainWindow = static_cast<QWidget *>(obs_frontend_get_main_window());
	QAction *action = mainWindow ? mainWindow->findChild<QAction *>(QStringLiteral("actionAddSource")) : nullptr;
	if (!CurrentScene())
		return;
	if (!action) {
		/* Fallback if OBS ever renames the action: the plugin's own menu */
		QMenu menu(this);
		FillAddMenu(&menu);
		menu.exec(QCursor::pos());
		return;
	}

	StopRedirect();
	obs_frontend_source_list scenes = {};
	obs_frontend_get_scenes(&scenes);
	for (size_t i = 0; i < scenes.sources.num; i++) {
		obs_source_t *scene = obs_source_get_ref(scenes.sources.array[i]);
		if (!scene)
			continue;
		signal_handler_connect(obs_source_get_signal_handler(scene), "item_add", OnRedirectItemAdd, this);
		redirectScenes.push_back(scene);
	}
	obs_frontend_source_list_free(&scenes);

	action->trigger();

	/* Find the dialog OBS just opened: name the canvas in its title and stop
	 * redirecting when it closes */
	QDialog *dialog = nullptr;
	for (QDialog *d : mainWindow->findChildren<QDialog *>()) {
		if (QString::fromLatin1(d->metaObject()->className()) == QStringLiteral("OBSBasicSourceSelect") &&
		    d->isVisible())
			dialog = d;
	}
	if (!dialog) {
		StopRedirect();
		return;
	}
	const QString canvasName = CanvasManager::Instance()->CanvasName(uuid);
	dialog->setWindowTitle(dialog->windowTitle() + QStringLiteral(" ") + QChar(0x2192) + QStringLiteral(" ") +
			       T("Canvas.DockTitle").arg(canvasName));
	addDialog = dialog;
	connect(dialog, &QObject::destroyed, this, &CanvasDock::StopRedirect);
	AddExistingDirectly(dialog);
}

/* The "add existing" button of OBS's dialog, for this canvas. Through the main
 * scene it would fail for the very scene shown there (a scene cannot contain
 * itself), and undo in OBS would take a source out of the main scene. Should
 * OBS change its dialog, its own button stays in place and the added item is
 * moved like a new source. */
void CanvasDock::AddExistingDirectly(QDialog *dialog)
{
	auto *button = dialog->findChild<QAbstractButton *>(QStringLiteral("addExistingButton"));
	auto *visibleBox = dialog->findChild<QCheckBox *>(QStringLiteral("sourceVisible"));
	if (!button || !visibleBox || !disconnect(button, &QAbstractButton::clicked, dialog, nullptr))
		return;

	SourceSearch *search = SourceSearch::Install(dialog);
	connect(button, &QAbstractButton::clicked, this, [this, dialog, visibleBox, search]() {
		const bool visible = visibleBox->isChecked();
		QList<QAbstractButton *> tiles = search ? search->SelectedTiles()
							: dialog->findChildren<QAbstractButton *>();
		for (QAbstractButton *tile : tiles) {
			if (QString::fromLatin1(tile->metaObject()->className()) !=
				    QStringLiteral("SourceSelectButton") ||
			    !tile->isChecked())
				continue;
			/* The label follows when the source is renamed meanwhile */
			auto *label = tile->findChild<QLabel *>(QStringLiteral("name"));
			const QString name = label ? label->text() : tile->accessibleName();
			obs_source_t *source = obs_get_source_by_name(name.toUtf8().constData());
			AddExistingSource(source, visible);
			obs_source_release(source);
		}
		dialog->close();
	});
}

void CanvasDock::StopRedirect()
{
	/* A dialog that is still closing must not end the redirect of the next one */
	if (addDialog)
		disconnect(addDialog, nullptr, this, nullptr);
	addDialog = nullptr;
	for (obs_source_t *scene : redirectScenes) {
		signal_handler_disconnect(obs_source_get_signal_handler(scene), "item_add", OnRedirectItemAdd, this);
		obs_source_release(scene);
	}
	redirectScenes.clear();
}

void CanvasDock::OnRedirectItemAdd(void *data, calldata_t *cd)
{
	auto *self = static_cast<CanvasDock *>(data);
	auto *item = static_cast<obs_sceneitem_t *>(calldata_ptr(cd, "item"));
	/* Only what the dialog adds: not, for example, remote control programs */
	if (!item || QThread::currentThread() != self->thread())
		return;
	obs_source_t *edited = EditedMainScene();
	const bool fromDialog = obs_scene_from_source(edited) == calldata_ptr(cd, "scene");
	obs_source_release(edited);
	if (!fromDialog)
		return;

	/* Hidden right away, so the main canvas never shows it */
	const bool visible = obs_sceneitem_visible(item);
	obs_sceneitem_set_visible(item, false);
	obs_sceneitem_addref(item);

	QPointer<CanvasDock> guard(self);
	QMetaObject::invokeMethod(
		self,
		[guard, item, visible]() {
			if (guard)
				guard->MoveToCanvas(item, visible);
			obs_sceneitem_release(item);
		},
		Qt::QueuedConnection);
}

void CanvasDock::MoveToCanvas(obs_sceneitem_t *item, bool visible)
{
	obs_source_t *source = obs_source_get_ref(obs_sceneitem_get_source(item));
	obs_sceneitem_remove(item);
	if (!source)
		return;

	AddExistingSource(source, visible);
	obs_source_release(source);
}

void CanvasDock::AddNewSource(const QString &id)
{
	obs_scene_t *scene = CurrentScene();
	if (!scene)
		return;

	const QString base = Str(obs_source_get_display_name(id.toUtf8().constData()));
	QString name = base;
	for (int i = 2;; i++) {
		obs_source_t *existing = obs_get_source_by_name(name.toUtf8().constData());
		if (!existing)
			break;
		obs_source_release(existing);
		name = base + QStringLiteral(" %1").arg(i);
	}

	bool ok = false;
	name = QInputDialog::getText(this, T("Canvas.AddSource"), T("Canvas.SourceName"), QLineEdit::Normal, name, &ok)
		       .trimmed();
	if (!ok || name.isEmpty())
		return;

	obs_source_t *existing = obs_get_source_by_name(name.toUtf8().constData());
	if (existing) {
		obs_source_release(existing);
		QMessageBox::warning(this, T("Canvas.AddSource"), T("Canvas.NameExists"));
		return;
	}

	obs_source_t *source = obs_source_create(id.toUtf8().constData(), name.toUtf8().constData(), nullptr, nullptr);
	if (!source)
		return;
	obs_scene_add(scene, source);
	RefreshSources();
	obs_frontend_open_source_properties(source);
	obs_source_release(source);
}

void CanvasDock::AddExistingSource(obs_source_t *source, bool visible)
{
	obs_scene_t *scene = CurrentScene();
	if (!scene || !source)
		return;
	if (obs_scene_get_source(scene) == source)
		return;
	if (obs_sceneitem_t *added = obs_scene_add(scene, source)) {
		obs_sceneitem_set_visible(added, visible);
		SelectOnlyItem(scene, added);
	}
	RefreshSources();
}

void CanvasDock::RemoveSource()
{
	obs_sceneitem_t *item = SelectedItem();
	if (!item)
		return;
	const QString name = Str(obs_source_get_name(obs_sceneitem_get_source(item)));
	if (AskYesNo(this, T("Canvas.RemoveSource"), T("Canvas.RemoveSourceText").arg(name))) {
		obs_sceneitem_remove(item);
		RefreshSources();
	}
}

void CanvasDock::MoveSource(enum obs_order_movement movement)
{
	if (obs_sceneitem_t *item = SelectedItem()) {
		obs_sceneitem_set_order(item, movement);
		RefreshSources();
	}
}

void CanvasDock::FitSource(enum obs_bounds_type type)
{
	obs_sceneitem_t *item = SelectedItem();
	obs_canvas_t *canvas = Canvas();
	obs_video_info ovi;
	if (item && canvas && obs_canvas_get_video_info(canvas, &ovi)) {
		vec2 pos;
		vec2_set(&pos, 0.0f, 0.0f);
		vec2 bounds;
		vec2_set(&bounds, (float)ovi.base_width, (float)ovi.base_height);
		obs_sceneitem_defer_update_begin(item);
		obs_sceneitem_set_rot(item, 0.0f);
		obs_sceneitem_set_alignment(item, OBS_ALIGN_LEFT | OBS_ALIGN_TOP);
		obs_sceneitem_set_pos(item, &pos);
		obs_sceneitem_set_bounds_type(item, type);
		obs_sceneitem_set_bounds_alignment(item, OBS_ALIGN_CENTER);
		obs_sceneitem_set_bounds(item, &bounds);
		obs_sceneitem_defer_update_end(item);
	}
	obs_canvas_release(canvas);
}

void CanvasDock::ShowSourceMenu(const QPoint &pos)
{
	QListWidgetItem *listItem = sourceList->itemAt(pos);
	if (listItem)
		sourceList->setCurrentItem(listItem);
	else
		sourceList->setCurrentItem(nullptr);
	ShowContextMenu(sourceList->viewport()->mapToGlobal(pos));
}

/* Projector on a monitor (full screen) or in a window, like OBS' menu */
void CanvasDock::FillProjectorMenu(QMenu *menu, bool canvasProjector, obs_source_t *source)
{
	const QList<QScreen *> screens = QGuiApplication::screens();
	const QString sourceName = source ? Str(obs_source_get_name(source)) : QString();
	auto open = [this, canvasProjector, sourceName](int monitor) {
		if (canvasProjector) {
			obs_canvas_t *canvas = Canvas();
			OpenCanvasProjector(canvas, monitor,
					    T("Projector.Title").arg(CanvasManager::Instance()->CanvasName(uuid)));
			obs_canvas_release(canvas);
		} else {
			obs_frontend_open_projector("Source", monitor, nullptr, sourceName.toUtf8().constData());
		}
	};
	for (int i = 0; i < screens.size(); i++) {
		const QRect g = screens[i]->geometry();
		const qreal r = screens[i]->devicePixelRatio();
		const QString label = T("Projector.Monitor")
					      .arg(i + 1)
					      .arg((int)(g.width() * r))
					      .arg((int)(g.height() * r))
					      .arg(g.x())
					      .arg(g.y());
		menu->addAction(label, this, [open, i]() { open(i); });
	}
	menu->addSeparator();
	menu->addAction(T("Projector.Window"), this, [open]() { open(-1); });
}

namespace {
struct CopiedTransform {
	bool valid = false;
	obs_transform_info info;
	obs_sceneitem_crop crop;
};
CopiedTransform copiedTransform;
} // namespace

/* Turns or flips the item around its middle, like OBS */
static void KeepCenter(obs_sceneitem_t *item, const std::function<void()> &change)
{
	vec3 before[4];
	ItemCorners(item, before);
	const float cx = (before[0].x + before[3].x) / 2.0f, cy = (before[0].y + before[3].y) / 2.0f;
	obs_sceneitem_defer_update_begin(item);
	change();
	obs_sceneitem_defer_update_end(item);
	obs_sceneitem_force_update_transform(item);
	vec3 after[4];
	ItemCorners(item, after);
	vec2 pos;
	obs_sceneitem_get_pos(item, &pos);
	pos.x += cx - (after[0].x + after[3].x) / 2.0f;
	pos.y += cy - (after[0].y + after[3].y) / 2.0f;
	obs_sceneitem_set_pos(item, &pos);
}

/* Centre on the canvas: horizontally, vertically or both */
static void CenterItem(obs_canvas_t *canvas, obs_sceneitem_t *it, bool h, bool v)
{
	obs_video_info ovi;
	if (!canvas || !it || !obs_canvas_get_video_info(canvas, &ovi))
		return;
	vec3 c[4];
	ItemCorners(it, c);
	float minX = c[0].x, maxX = c[0].x, minY = c[0].y, maxY = c[0].y;
	for (const vec3 &p : c) {
		minX = std::min(minX, p.x);
		maxX = std::max(maxX, p.x);
		minY = std::min(minY, p.y);
		maxY = std::max(maxY, p.y);
	}
	vec2 pos;
	obs_sceneitem_get_pos(it, &pos);
	if (h)
		pos.x += ovi.base_width / 2.0f - (minX + maxX) / 2.0f;
	if (v)
		pos.y += ovi.base_height / 2.0f - (minY + maxY) / 2.0f;
	obs_sceneitem_set_pos(it, &pos);
}

void CanvasDock::FillTransformMenu(QMenu *menu, obs_sceneitem_t *item)
{
	const int64_t id = obs_sceneitem_get_id(item);
	auto withItem = [this, id](std::function<void(obs_sceneitem_t *)> fn) {
		return [this, id, fn]() {
			obs_scene_t *scene = CurrentScene();
			if (obs_sceneitem_t *it = scene ? obs_scene_find_sceneitem_by_id(scene, id) : nullptr)
				fn(it);
		};
	};
	QAction *edit = menu->addAction(T("Transform.Edit"), this, withItem([](obs_sceneitem_t *it) {
						obs_frontend_open_sceneitem_edit_transform(it);
					}));
	edit->setShortcut(QKeySequence(QStringLiteral("Ctrl+E")));
	menu->addAction(T("Transform.Copy"), this, withItem([](obs_sceneitem_t *it) {
				copiedTransform.valid = true;
				obs_sceneitem_get_info2(it, &copiedTransform.info);
				obs_sceneitem_get_crop(it, &copiedTransform.crop);
			}));
	QAction *paste = menu->addAction(T("Transform.Paste"), this, withItem([](obs_sceneitem_t *it) {
						 obs_sceneitem_defer_update_begin(it);
						 obs_sceneitem_set_info2(it, &copiedTransform.info);
						 obs_sceneitem_set_crop(it, &copiedTransform.crop);
						 obs_sceneitem_defer_update_end(it);
					 }));
	paste->setEnabled(copiedTransform.valid);
	menu->addAction(T("Transform.Reset"), this, withItem([](obs_sceneitem_t *it) {
				obs_sceneitem_defer_update_begin(it);
				vec2 pos{0.0f, 0.0f}, scale{1.0f, 1.0f};
				obs_sceneitem_crop crop = {};
				obs_sceneitem_set_pos(it, &pos);
				obs_sceneitem_set_scale(it, &scale);
				obs_sceneitem_set_rot(it, 0.0f);
				obs_sceneitem_set_alignment(it, OBS_ALIGN_LEFT | OBS_ALIGN_TOP);
				obs_sceneitem_set_bounds_type(it, OBS_BOUNDS_NONE);
				obs_sceneitem_set_crop(it, &crop);
				obs_sceneitem_defer_update_end(it);
			}));
	menu->addSeparator();
	auto rotate = [](float by) {
		return [by](obs_sceneitem_t *it) {
			KeepCenter(it, [it, by]() {
				float rot = std::fmod(obs_sceneitem_get_rot(it) + by, 360.0f);
				if (rot < 0)
					rot += 360.0f;
				obs_sceneitem_set_rot(it, rot);
			});
		};
	};
	menu->addAction(T("Transform.Rotate90CW"), this, withItem(rotate(90.0f)));
	menu->addAction(T("Transform.Rotate90CCW"), this, withItem(rotate(-90.0f)));
	menu->addAction(T("Transform.Rotate180"), this, withItem(rotate(180.0f)));
	menu->addSeparator();
	auto flip = [](bool horizontal) {
		return [horizontal](obs_sceneitem_t *it) {
			KeepCenter(it, [it, horizontal]() {
				vec2 scale;
				obs_sceneitem_get_scale(it, &scale);
				if (horizontal)
					scale.x = -scale.x;
				else
					scale.y = -scale.y;
				obs_sceneitem_set_scale(it, &scale);
			});
		};
	};
	menu->addAction(T("Transform.FlipH"), this, withItem(flip(true)));
	menu->addAction(T("Transform.FlipV"), this, withItem(flip(false)));
	menu->addSeparator();
	QAction *fit = menu->addAction(T("Transform.Fit"), this, [this]() { FitSource(OBS_BOUNDS_SCALE_INNER); });
	fit->setShortcut(QKeySequence(QStringLiteral("Ctrl+F")));
	QAction *stretch = menu->addAction(T("Transform.Stretch"), this, [this]() { FitSource(OBS_BOUNDS_STRETCH); });
	stretch->setShortcut(QKeySequence(QStringLiteral("Ctrl+S")));
	menu->addAction(T("Canvas.Fill"), this, [this]() { FitSource(OBS_BOUNDS_SCALE_OUTER); });
	auto center = [this](bool h, bool v) {
		return [this, h, v](obs_sceneitem_t *it) {
			obs_canvas_t *canvas = Canvas();
			CenterItem(canvas, it, h, v);
			obs_canvas_release(canvas);
		};
	};
	QAction *centerBoth = menu->addAction(T("Transform.Center"), this, withItem(center(true, true)));
	centerBoth->setShortcut(QKeySequence(QStringLiteral("Ctrl+D")));
	menu->addAction(T("Transform.CenterV"), this, withItem(center(false, true)));
	menu->addAction(T("Transform.CenterH"), this, withItem(center(true, false)));
}

void CanvasDock::ShowContextMenu(const QPoint &globalPos)
{
	obs_sceneitem_t *item = SelectedItem();
	obs_source_t *source = item ? obs_sceneitem_get_source(item) : nullptr;

	QMenu menu(this);
	menu.addAction(T("Canvas.AddSource"), this, &CanvasDock::OpenAddSource);
	menu.addSeparator();
	FillProjectorMenu(menu.addMenu(T("Projector.Preview")), true, nullptr);
	if (source)
		FillProjectorMenu(menu.addMenu(T("Projector.Source")), false, source);

	if (item) {
		menu.addSeparator();
		QMenu *order = menu.addMenu(T("Canvas.Order"));
		order->addAction(T("Canvas.MoveTop"), this, [this]() { MoveSource(OBS_ORDER_MOVE_TOP); });
		order->addAction(T("Canvas.MoveUp"), this, [this]() { MoveSource(OBS_ORDER_MOVE_UP); });
		order->addAction(T("Canvas.MoveDown"), this, [this]() { MoveSource(OBS_ORDER_MOVE_DOWN); });
		order->addAction(T("Canvas.MoveBottom"), this, [this]() { MoveSource(OBS_ORDER_MOVE_BOTTOM); });
		FillTransformMenu(menu.addMenu(T("Canvas.Transform")), item);

		menu.addSeparator();
		QAction *remove = menu.addAction(T("Canvas.RemoveSource"), this, &CanvasDock::RemoveSource);
		remove->setShortcut(QKeySequence(Qt::Key_Delete));
		QAction *rename =
			menu.addAction(T("Canvas.RenameSource"), this, [this, source]() { RenameSource(source); });
		rename->setShortcut(QKeySequence(Qt::Key_F2));

		menu.addSeparator();
		menu.addAction(T("Canvas.Filters"), this, [source]() { obs_frontend_open_source_filters(source); });
		menu.addAction(T("Canvas.Properties"), this,
			       [source]() { obs_frontend_open_source_properties(source); });
	}
	menu.exec(globalPos);
}

/* Like OBS: the name must be unique among all sources */
void CanvasDock::RenameSource(obs_source_t *source)
{
	if (!source)
		return;
	const QString oldName = QString::fromUtf8(obs_source_get_name(source));
	QString name = oldName;
	for (;;) {
		bool ok = false;
		name = QInputDialog::getText(this, T("Canvas.RenameSource"), T("Canvas.SourceName"), QLineEdit::Normal,
					     name, &ok)
			       .trimmed();
		if (!ok || name.isEmpty() || name == oldName)
			return;
		obs_source_t *existing = obs_get_source_by_name(name.toUtf8().constData());
		obs_source_release(existing);
		if (!existing)
			break;
		QMessageBox::warning(this, T("Canvas.RenameSource"), T("Canvas.NameExists"));
	}
	obs_source_set_name(source, name.toUtf8().constData());
	RefreshSources();
}
