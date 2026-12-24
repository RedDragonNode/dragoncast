/*
DragonCast - multistreaming plugin for OBS Studio
Copyright (C) 2026 RedDragonNode

This program is free software; you can redistribute it and/or modify
it under the terms of the GNU General Public License as published by
the Free Software Foundation; either version 2 of the License, or
(at your option) any later version.
*/

#include "source-search.hpp"
#include "obs-style.hpp"

#include <obs-module.h>
#include <obs-frontend-api.h>
#include <graphics/graphics.h>

#include <QCoreApplication>
#include <QDialog>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QPainter>
#include <QScrollArea>
#include <QScrollBar>
#include <QStyleOptionButton>
#include <QVBoxLayout>

#include <algorithm>

static constexpr int ThumbnailWidth = 160;
static constexpr int ThumbnailHeight = 90;

static QString T(const char *key)
{
	return QString::fromUtf8(obs_module_text(key));
}

/* ---- Tile ---- */

SourceSelectButton::SourceSelectButton(const QString &name, const QString &sourceUuid, const QIcon &icon,
				       QWidget *parent)
	: QAbstractButton(parent),
	  uuid(sourceUuid)
{
	setCheckable(true);
	setAccessibleName(name);
	setToolTip(name);
	setFocusPolicy(Qt::StrongFocus);
	setAttribute(Qt::WA_Hover);

	auto *layout = new QVBoxLayout(this);
	layout->setContentsMargins(0, 0, 0, 0);
	layout->setSpacing(0);

	image = new QLabel(this);
	image->setObjectName(QStringLiteral("thumbnail"));
	image->setAttribute(Qt::WA_TransparentForMouseEvents);
	image->setFixedSize(ThumbnailWidth, ThumbnailHeight);
	image->setAlignment(Qt::AlignCenter);
	image->setPixmap(icon.pixmap(QSize(45, 45)));

	auto *label = new QLabel(name, this);
	label->setObjectName(QStringLiteral("name"));
	label->setTextFormat(Qt::PlainText);
	label->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
	label->setAttribute(Qt::WA_TransparentForMouseEvents);

	layout->addWidget(image);
	layout->addWidget(label);
}

void SourceSelectButton::SetThumbnail(const QImage &picture)
{
	if (!picture.isNull())
		image->setPixmap(QPixmap::fromImage(picture));
}

void SourceSelectButton::ApplyThemeMargins(const QSize &size)
{
	QStyleOptionButton option;
	option.initFrom(this);
	option.rect = QRect(QPoint(0, 0), size);
	const QRect inner = style()->subElementRect(QStyle::SE_PushButtonContents, &option, this);
	if (inner.isValid())
		layout()->setContentsMargins(std::max(0, inner.left()), std::max(0, inner.top()),
					     std::max(0, size.width() - inner.right() - 1),
					     std::max(0, size.height() - inner.bottom() - 1));
}

QSize SourceSelectButton::TileSize()
{
	ensurePolished();
	for (QLabel *label : findChildren<QLabel *>())
		label->ensurePolished();
	/* Large enough for any margin of the theme to show */
	ApplyThemeMargins(QSize(ThumbnailWidth * 2, ThumbnailHeight * 3));
	return layout()->totalSizeHint();
}

void SourceSelectButton::resizeEvent(QResizeEvent *)
{
	ApplyThemeMargins(size());
}

void SourceSelectButton::paintEvent(QPaintEvent *)
{
	QPainter painter(this);
	QStyleOptionButton option;
	option.initFrom(this);
	if (isChecked())
		option.state |= QStyle::State_On;
	if (isDown())
		option.state |= QStyle::State_Sunken;
	style()->drawControl(QStyle::CE_PushButton, &option, &painter, this);
}

/* ---- Tiles next to and below each other ---- */

class SourceTileArea : public QWidget {
public:
	using QWidget::QWidget;

	std::vector<SourceSelectButton *> tiles;

	void Clear()
	{
		qDeleteAll(tiles);
		tiles.clear();
		tileSize = QSize();
	}

	void Arrange()
	{
		if (tiles.empty())
			return;
		if (!tileSize.isValid())
			tileSize = tiles.front()->TileSize();
		const int columns = std::max(1, width() / std::max(1, tileSize.width()));
		int shown = 0;
		for (SourceSelectButton *tile : tiles) {
			if (tile->isHidden())
				continue;
			tile->setGeometry(
				QRect(QPoint(shown % columns * tileSize.width(), shown / columns * tileSize.height()),
				      tileSize));
			shown++;
		}
		setMinimumHeight((shown + columns - 1) / columns * tileSize.height());
	}

protected:
	void resizeEvent(QResizeEvent *) override { Arrange(); }

private:
	QSize tileSize;
};

/* ---- Thumbnails ---- */

/* The current picture of a source, fitted into the size of a tile */
static QImage RenderThumbnail(obs_source_t *source)
{
	const uint32_t cx = obs_source_get_width(source);
	const uint32_t cy = obs_source_get_height(source);
	if (!cx || !cy || !(obs_source_get_output_flags(source) & OBS_SOURCE_VIDEO))
		return QImage();

	const QSize size = QSize((int)cx, (int)cy)
				   .scaled(ThumbnailWidth, ThumbnailHeight, Qt::KeepAspectRatio)
				   .expandedTo(QSize(1, 1));
	const uint32_t w = (uint32_t)size.width();
	const uint32_t h = (uint32_t)size.height();
	QImage picture;

	obs_enter_graphics();
	gs_texrender_t *render = gs_texrender_create(GS_BGRA, GS_ZS_NONE);
	gs_stagesurf_t *stage = gs_stagesurface_create(w, h, GS_BGRA);
	if (render && stage && gs_texrender_begin(render, w, h)) {
		vec4 black;
		vec4_set(&black, 0.0f, 0.0f, 0.0f, 1.0f);
		gs_clear(GS_CLEAR_COLOR, &black, 0.0f, 0);
		gs_ortho(0.0f, (float)cx, 0.0f, (float)cy, -100.0f, 100.0f);
		obs_source_inc_showing(source);
		obs_source_video_render(source);
		obs_source_dec_showing(source);
		gs_texrender_end(render);

		gs_stage_texture(stage, gs_texrender_get_texture(render));
		uint8_t *data = nullptr;
		uint32_t linesize = 0;
		if (gs_stagesurface_map(stage, &data, &linesize)) {
			picture = QImage(data, (int)w, (int)h, (int)linesize, QImage::Format_RGB32).copy();
			gs_stagesurface_unmap(stage);
		}
	}
	gs_stagesurface_destroy(stage);
	gs_texrender_destroy(render);
	obs_leave_graphics();
	return picture;
}

/* ---- Search ---- */

SourceSearch *SourceSearch::Install(QDialog *dialog)
{
	auto *container = dialog->findChild<QWidget *>(QStringLiteral("selectSourceContainer"));
	auto *frame = dialog->findChild<QWidget *>(QStringLiteral("selectSourceFrame"));
	auto *existing = dialog->findChild<QWidget *>(QStringLiteral("existingScrollArea"));
	auto *list = dialog->findChild<QWidget *>(QStringLiteral("existingListFrame"));
	auto *types = dialog->findChild<QListWidget *>(QStringLiteral("sourceTypeList"));
	auto *none = dialog->findChild<QWidget *>(QStringLiteral("noExistingLabel"));
	auto *button = dialog->findChild<QAbstractButton *>(QStringLiteral("addExistingButton"));
	auto *outer = container ? qobject_cast<QVBoxLayout *>(container->layout()) : nullptr;
	auto *inner = frame ? qobject_cast<QVBoxLayout *>(frame->layout()) : nullptr;
	if (!outer || !inner || !existing || !list || !list->layout() || !types || !none || !button ||
	    outer->indexOf(frame) < 0 || inner->indexOf(existing) < 0)
		return nullptr;

	auto *search = new SourceSearch(dialog, frame);
	outer->insertWidget(outer->indexOf(frame), search->field);
	inner->insertWidget(inner->indexOf(existing) + 1, search, 1);
	QWidget::setTabOrder(types, search->field);
	search->TypeChanged();
	/* Shown now and not later by the layout: only then it can get the focus */
	search->field->show();
	search->field->setFocus();
	return search;
}

SourceSearch::SourceSearch(QDialog *dialog_, QWidget *parent) : QWidget(parent), dialog(dialog_)
{
	typeList = dialog->findChild<QListWidget *>(QStringLiteral("sourceTypeList"));
	addButton = dialog->findChild<QAbstractButton *>(QStringLiteral("addExistingButton"));
	existingArea = dialog->findChild<QWidget *>(QStringLiteral("existingScrollArea"));
	noExisting = dialog->findChild<QWidget *>(QStringLiteral("noExistingLabel"));
	existingLayout = dialog->findChild<QWidget *>(QStringLiteral("existingListFrame"))->layout();

	field = new QLineEdit(dialog);
	field->setObjectName(QStringLiteral("dragoncastSourceSearch"));
	field->setClearButtonEnabled(true);
	field->installEventFilter(this);

	auto *layout = new QVBoxLayout(this);
	layout->setContentsMargins(0, 0, 0, 0);
	nothingFound = new QLabel(this);
	nothingFound->setTextFormat(Qt::PlainText);
	nothingFound->setWordWrap(true);
	layout->addWidget(nothingFound);
	scroll = new QScrollArea(this);
	scroll->setFrameShape(QFrame::NoFrame);
	scroll->setWidgetResizable(true);
	scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
	area = new SourceTileArea();
	scroll->setWidget(area);
	/* The background of the frame around it, like OBS's own list */
	scroll->viewport()->setAutoFillBackground(false);
	area->setAutoFillBackground(false);
	layout->addWidget(scroll, 1);
	hide();

	thumbnailTimer.setInterval(20);
	connect(&thumbnailTimer, &QTimer::timeout, this, &SourceSearch::RenderNextThumbnail);
	connect(scroll->verticalScrollBar(), &QScrollBar::valueChanged, this, [this]() { thumbnailTimer.start(); });
	connect(field, &QLineEdit::textChanged, this, &SourceSearch::Filter);
	connect(typeList, &QListWidget::currentItemChanged, this, &SourceSearch::TypeChanged);
	/* Choose a type, then type the name right away */
	connect(typeList, &QListWidget::itemClicked, field, [this]() { field->setFocus(); });
}

bool SourceSearch::Active() const
{
	return field && !field->text().trimmed().isEmpty();
}

/* OBS keeps the type in this role; "_recent" is the page it opens with */
QString SourceSearch::CurrentType() const
{
	const QListWidgetItem *item = typeList->currentItem();
	const QString type = item ? item->data(Qt::UserRole + 1).toString() : QString();
	return type == QStringLiteral("_recent") ? QString() : type;
}

void SourceSearch::TypeChanged()
{
	field->setPlaceholderText(CurrentType().isEmpty() ? T("Canvas.SearchAll")
							  : T("Canvas.SearchIn").arg(typeList->currentItem()->text()));
	/* OBS has just shown its own list again */
	if (Active())
		Filter();
}

void SourceSearch::BuildTiles()
{
	struct Entry {
		QString name;
		QString uuid;
		QIcon icon;
		QString type;
	};
	std::vector<Entry> entries;
	auto add = [](void *param, obs_source_t *source) {
		if (!obs_source_removed(source) && !obs_source_is_group(source))
			static_cast<std::vector<Entry> *>(param)->push_back(
				{QString::fromUtf8(obs_source_get_name(source)),
				 QString::fromUtf8(obs_source_get_uuid(source)), ObsStyle::SourceIcon(source),
				 QString::fromUtf8(obs_source_get_unversioned_id(source))});
		return true;
	};
	obs_enum_sources(add, &entries);
	obs_frontend_source_list scenes = {};
	obs_frontend_get_scenes(&scenes);
	for (size_t i = 0; i < scenes.sources.num; i++)
		add(&entries, scenes.sources.array[i]);
	obs_frontend_source_list_free(&scenes);
	std::sort(entries.begin(), entries.end(),
		  [](const Entry &a, const Entry &b) { return QString::localeAwareCompare(a.name, b.name) < 0; });

	area->Clear();
	QWidget *previous = field;
	for (const Entry &entry : entries) {
		auto *tile = new SourceSelectButton(entry.name, entry.uuid, entry.icon, area);
		tile->setProperty("sourceType", entry.type);
		connect(tile, &QAbstractButton::clicked, this, [this, tile]() { TileClicked(tile); });
		area->tiles.push_back(tile);
		QWidget::setTabOrder(previous, tile);
		previous = tile;
	}
}

void SourceSearch::Filter()
{
	const bool active = Active();
	if (active) {
		if (!shown)
			BuildTiles();
		const QStringList words = field->text().simplified().split(QLatin1Char(' '));
		const QString type = CurrentType();
		int count = 0;
		for (SourceSelectButton *tile : area->tiles) {
			const bool match = (type.isEmpty() || tile->property("sourceType").toString() == type) &&
					   std::all_of(words.begin(), words.end(), [tile](const QString &word) {
						   return tile->Name().contains(word, Qt::CaseInsensitive);
					   });
			/* What is no longer shown must not be added */
			if (!match)
				tile->setChecked(false);
			tile->setVisible(match);
			count += match;
		}
		area->Arrange();
		scroll->verticalScrollBar()->setValue(0);
		nothingFound->setText(T("Canvas.SearchNone").arg(field->text().trimmed()));
		nothingFound->setVisible(count == 0);
		scroll->setVisible(count > 0);
		existingArea->hide();
		noExisting->hide();
		show();
		thumbnailTimer.start();
	} else if (shown) {
		thumbnailTimer.stop();
		hide();
		area->Clear();
		/* The way OBS leaves them after choosing a type */
		const bool some = existingLayout->count() > 0 || CurrentType().isEmpty();
		existingArea->setVisible(some);
		noExisting->setVisible(!some);
	}
	shown = active;
	UpdateButton();
}

/* Like OBS: a click selects one, with Ctrl or Shift several */
void SourceSearch::TileClicked(SourceSelectButton *tile)
{
	if (!(QGuiApplication::keyboardModifiers() & (Qt::ControlModifier | Qt::ShiftModifier))) {
		for (SourceSelectButton *other : area->tiles) {
			if (other == tile || !other->isChecked())
				continue;
			other->setChecked(false);
			tile->setChecked(true);
		}
	}
	UpdateButton();
}

QList<QAbstractButton *> SourceSearch::SelectedTiles() const
{
	QList<QAbstractButton *> selected;
	if (Active()) {
		for (SourceSelectButton *tile : area->tiles)
			if (tile->isChecked())
				selected.append(tile);
		return selected;
	}
	for (int i = 0; i < existingLayout->count(); i++) {
		auto *tile = qobject_cast<QAbstractButton *>(existingLayout->itemAt(i)->widget());
		if (tile && tile->isChecked())
			selected.append(tile);
	}
	return selected;
}

void SourceSearch::UpdateButton()
{
	const qsizetype count = SelectedTiles().size();
	addButton->setEnabled(count > 0);
	const char *key = count > 0 ? "Basic.SourceSelect.AddExisting" : "Basic.SourceSelect.NoSelection";
	const QString text = QString::fromUtf8(obs_frontend_get_locale_string(key));
	addButton->setText(count > 0 ? text.arg(count) : text);
}

bool SourceSearch::eventFilter(QObject *object, QEvent *event)
{
	if (object != field || event->type() != QEvent::KeyPress)
		return QWidget::eventFilter(object, event);

	const int key = static_cast<QKeyEvent *>(event)->key();
	if (key == Qt::Key_Escape && !field->text().isEmpty()) {
		field->clear();
		return true;
	}
	/* While nothing is searched, the keys do what they do in OBS's dialog */
	if (!Active()) {
		if (key != Qt::Key_Up && key != Qt::Key_Down)
			return false;
		QCoreApplication::sendEvent(typeList, event);
		return true;
	}
	if (key != Qt::Key_Return && key != Qt::Key_Enter)
		return false;

	/* Enter adds the selected ones or the only one found. It never reaches
	 * the dialog, where it would press one of its buttons. */
	if (SelectedTiles().isEmpty()) {
		std::vector<SourceSelectButton *> found;
		std::copy_if(area->tiles.begin(), area->tiles.end(), std::back_inserter(found),
			     [](const SourceSelectButton *tile) { return !tile->isHidden(); });
		if (found.empty())
			return true;
		found.front()->setChecked(true);
		UpdateButton();
		if (found.size() > 1)
			return true;
	}
	addButton->click();
	return true;
}

/* One at a time, so that typing stays smooth; only what can be seen */
void SourceSearch::RenderNextThumbnail()
{
	for (SourceSelectButton *tile : area->tiles) {
		if (tile->thumbnailDone || tile->visibleRegion().isEmpty())
			continue;
		tile->thumbnailDone = true;
		if (obs_source_t *source = obs_get_source_by_uuid(tile->SourceUuid().toUtf8().constData())) {
			tile->SetThumbnail(RenderThumbnail(source));
			obs_source_release(source);
		}
		return;
	}
	thumbnailTimer.stop();
}
