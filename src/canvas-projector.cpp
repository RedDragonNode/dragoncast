/*
DragonCast - multistreaming plugin for OBS Studio
Copyright (C) 2026 RedDragonNode

This program is free software; you can redistribute it and/or modify
it under the terms of the GNU General Public License as published by
the Free Software Foundation; either version 2 of the License, or
(at your option) any later version.
*/

#include "canvas-projector.hpp"

#include <obs-module.h>

#include <QContextMenuEvent>
#include <QGuiApplication>
#include <QKeyEvent>
#include <QList>
#include <QMenu>
#include <QPointer>
#include <QScreen>
#include <QWidget>
#include <QWindow>

#include <algorithm>

static QString T(const char *key)
{
	return QString::fromUtf8(obs_module_text(key));
}

namespace {

class CanvasProjector : public QWidget {
public:
	CanvasProjector(obs_canvas_t *canvas, const QString &title)
		: QWidget(nullptr, Qt::Window),
		  weakCanvas(obs_canvas_get_weak_canvas(canvas))
	{
		setAttribute(Qt::WA_DeleteOnClose);
		setAttribute(Qt::WA_PaintOnScreen);
		setAttribute(Qt::WA_StaticContents);
		setAttribute(Qt::WA_NoSystemBackground);
		setAttribute(Qt::WA_OpaquePaintEvent);
		setAttribute(Qt::WA_NativeWindow);
		setWindowTitle(title);
	}

	~CanvasProjector() override
	{
		DestroyDisplay();
		obs_weak_canvas_release(weakCanvas);
	}

	QPaintEngine *paintEngine() const override { return nullptr; }

protected:
	void showEvent(QShowEvent *event) override
	{
		QWidget::showEvent(event);
		CreateDisplay();
	}

	void resizeEvent(QResizeEvent *event) override
	{
		QWidget::resizeEvent(event);
		if (display) {
			const qreal r = devicePixelRatioF();
			obs_display_resize(display, (uint32_t)std::max(1, (int)(width() * r)),
					   (uint32_t)std::max(1, (int)(height() * r)));
		}
	}

	void keyPressEvent(QKeyEvent *event) override
	{
		if (event->key() == Qt::Key_Escape)
			close();
		else
			QWidget::keyPressEvent(event);
	}

	void contextMenuEvent(QContextMenuEvent *event) override
	{
		QMenu menu(this);
		menu.addAction(T("Projector.Close"), this, &QWidget::close);
		menu.exec(event->globalPos());
	}

private:
	void CreateDisplay()
	{
		if (display || !windowHandle())
			return;
		const qreal r = devicePixelRatioF();
		gs_init_data info = {};
		info.cx = (uint32_t)std::max(1, (int)(width() * r));
		info.cy = (uint32_t)std::max(1, (int)(height() * r));
		info.format = GS_BGRA;
		info.zsformat = GS_ZS_NONE;
#ifdef _WIN32
		info.window.hwnd = (HWND)winId();
#endif
		display = obs_display_create(&info, 0xFF000000);
		if (display)
			obs_display_add_draw_callback(display, Draw, this);
	}

	void DestroyDisplay()
	{
		if (!display)
			return;
		obs_display_remove_draw_callback(display, Draw, this);
		obs_display_destroy(display);
		display = nullptr;
	}

	/* The canvas picture, as large as fits (graphics thread) */
	static void Draw(void *data, uint32_t cx, uint32_t cy)
	{
		auto *self = static_cast<CanvasProjector *>(data);
		obs_canvas_t *canvas = obs_weak_canvas_get_canvas(self->weakCanvas);
		if (!canvas)
			return;
		obs_video_info ovi;
		if (obs_canvas_has_video(canvas) && obs_canvas_get_video_info(canvas, &ovi) && ovi.base_width &&
		    ovi.base_height) {
			const float scale = std::min((float)cx / ovi.base_width, (float)cy / ovi.base_height);
			const int w = (int)(ovi.base_width * scale);
			const int h = (int)(ovi.base_height * scale);
			gs_viewport_push();
			gs_projection_push();
			gs_ortho(0.0f, (float)ovi.base_width, 0.0f, (float)ovi.base_height, -100.0f, 100.0f);
			gs_set_viewport(((int)cx - w) / 2, ((int)cy - h) / 2, w, h);
			obs_render_canvas_texture(canvas);
			gs_projection_pop();
			gs_viewport_pop();
		}
		obs_canvas_release(canvas);
	}

	obs_weak_canvas_t *weakCanvas;
	obs_display_t *display = nullptr;
};

QList<QPointer<CanvasProjector>> projectors;

} // namespace

void OpenCanvasProjector(obs_canvas_t *canvas, int monitor, const QString &title)
{
	if (!canvas)
		return;
	auto *p = new CanvasProjector(canvas, title);
	projectors.append(p);
	const QList<QScreen *> screens = QGuiApplication::screens();
	if (monitor >= 0 && monitor < screens.size()) {
		p->setGeometry(screens[monitor]->geometry());
		p->showFullScreen();
		return;
	}
	/* In a window with the canvas' shape */
	obs_video_info ovi;
	int w = 960, h = 540;
	if (obs_canvas_get_video_info(canvas, &ovi) && ovi.base_width && ovi.base_height) {
		if (ovi.base_height > ovi.base_width) {
			h = 860;
			w = (int)(860.0 * ovi.base_width / ovi.base_height);
		} else {
			h = (int)(960.0 * ovi.base_height / ovi.base_width);
		}
	}
	p->resize(w, h);
	p->show();
}

void CloseCanvasProjectors()
{
	for (const QPointer<CanvasProjector> &p : projectors)
		if (p)
			delete p.data();
	projectors.clear();
}
