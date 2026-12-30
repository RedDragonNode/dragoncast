/*
DragonCast - multistreaming plugin for OBS Studio
Copyright (C) 2026 RedDragonNode

This program is free software; you can redistribute it and/or modify
it under the terms of the GNU General Public License as published by
the Free Software Foundation; either version 2 of the License, or
(at your option) any later version.
*/

#include "emoji-picker.hpp"

#include <obs-module.h>
#include <plugin-support.h>

#include <QAction>
#include <QButtonGroup>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QFrame>
#include <QHBoxLayout>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMouseEvent>
#include <QPainter>
#include <QPlainTextEdit>
#include <QPointer>
#include <QSaveFile>
#include <QScreen>
#include <QScrollBar>
#include <QSignalBlocker>
#include <QStyledItemDelegate>
#include <QToolButton>
#include <QVBoxLayout>

#include <algorithm>

static const int CellSize = 34;
static const int EmojiSize = 21;
static const int Columns = 10;
static const int Rows = 7;
static const int RecentMax = 30;

static QString T(const char *key)
{
	return QString::fromUtf8(obs_module_text(key));
}

static QFont EmojiFont(int pixels)
{
	QFont font(QStringLiteral("Segoe UI Emoji"));
	font.setPixelSize(pixels);
	return font;
}

static QPixmap EmojiPixmap(const QString &emoji, int size, qreal ratio)
{
	QPixmap pixmap(QSize(size, size) * ratio);
	pixmap.setDevicePixelRatio(ratio);
	pixmap.fill(Qt::transparent);
	QPainter painter(&pixmap);
	painter.setFont(EmojiFont(size * 3 / 4));
	painter.drawText(QRect(0, 0, size, size), Qt::AlignCenter, emoji);
	return pixmap;
}

/* ---- The list: data/emoji/emojis.txt ---- */

struct Emoji {
	QString text;
	QString name;
	/* German and English words, in lower case */
	QStringList words;
	int category;
};

struct EmojiList {
	struct Category {
		QString icon;
		QString key;
	};
	QList<Category> categories;
	QList<Emoji> emojis;

	static const EmojiList &Get()
	{
		static const EmojiList list = Load();
		return list;
	}

	const Emoji *Find(const QString &text) const
	{
		for (const Emoji &e : emojis)
			if (e.text == text)
				return &e;
		return nullptr;
	}

private:
	/* "# icon key" starts a category, "emoji German, words | English, words" is an entry */
	static EmojiList Load()
	{
		EmojiList list;
		char *path = obs_module_file("emoji/emojis.txt");
		QFile file(path ? QString::fromUtf8(path) : QString());
		bfree(path);
		if (!file.open(QIODevice::ReadOnly)) {
			obs_log(LOG_WARNING, "emoji list is missing (data/emoji/emojis.txt)");
			return list;
		}
		const bool german = QString::fromUtf8(obs_get_locale()).startsWith(QLatin1String("de"));
		for (const QString &raw : QString::fromUtf8(file.readAll()).split(QLatin1Char('\n'))) {
			const QString line = raw.trimmed();
			if (line.startsWith(QLatin1String("# "))) {
				list.categories.append(
					{line.section(QLatin1Char(' '), 1, 1), line.section(QLatin1Char(' '), 2)});
				continue;
			}
			const QString names = line.section(QLatin1Char(' '), 1);
			if (names.isEmpty() || list.categories.isEmpty())
				continue;
			const QString own = names.section(QLatin1Char('|'), german ? 0 : 1, german ? 0 : 1);
			Emoji e;
			e.text = line.section(QLatin1Char(' '), 0, 0);
			e.name = own.section(QLatin1Char(','), 0, 0).trimmed();
			for (QString word :
			     names.toLower().replace(QLatin1Char('|'), QLatin1Char(',')).split(QLatin1Char(',')))
				e.words.append(word.trimmed());
			e.category = (int)list.categories.size() - 1;
			list.emojis.append(e);
		}
		return list;
	}
};

/* ---- Recently used, the same in every profile ---- */

static QString RecentFile()
{
	char *path = obs_module_config_path("emojis.json");
	const QString file = QString::fromUtf8(path ? path : "");
	bfree(path);
	return file;
}

static QStringList LoadRecent()
{
	QStringList recent;
	QFile file(RecentFile());
	if (file.open(QIODevice::ReadOnly)) {
		const QJsonObject root = QJsonDocument::fromJson(file.readAll()).object();
		for (const QJsonValue &v : root.value(QStringLiteral("recent")).toArray())
			if (EmojiList::Get().Find(v.toString()) && !recent.contains(v.toString()))
				recent.append(v.toString());
	}
	return recent.mid(0, RecentMax);
}

static void SaveRecent(const QStringList &recent)
{
	const QString path = RecentFile();
	QDir().mkpath(QFileInfo(path).absolutePath());
	QSaveFile file(path);
	if (!file.open(QIODevice::WriteOnly))
		return;
	file.write(QJsonDocument(QJsonObject{{QStringLiteral("recent"), QJsonArray::fromStringList(recent)}}).toJson());
	if (!file.commit())
		obs_log(LOG_WARNING, "could not save %s", path.toUtf8().constData());
}

/* ---- The popup ---- */

/* Only the emoji, centred, on the hover or selection colour of the theme */
class EmojiDelegate : public QStyledItemDelegate {
public:
	using QStyledItemDelegate::QStyledItemDelegate;

	QSize sizeHint(const QStyleOptionViewItem &, const QModelIndex &) const override
	{
		return QSize(CellSize, CellSize);
	}

	void paint(QPainter *painter, const QStyleOptionViewItem &option, const QModelIndex &index) const override
	{
		painter->save();
		if (option.state & (QStyle::State_MouseOver | QStyle::State_Selected)) {
			QColor color = option.palette.color(QPalette::Highlight);
			if (!(option.state & QStyle::State_Selected))
				color.setAlpha(110);
			painter->setRenderHint(QPainter::Antialiasing);
			painter->setPen(Qt::NoPen);
			painter->setBrush(color);
			painter->drawRoundedRect(option.rect.adjusted(1, 1, -1, -1), 4, 4);
		}
		painter->setFont(EmojiFont(EmojiSize));
		painter->setPen(option.palette.color(QPalette::Text));
		painter->drawText(option.rect, Qt::AlignCenter, index.data(Qt::UserRole).toString());
		painter->restore();
	}
};

class EmojiPicker : public QFrame {
public:
	EmojiPicker(QWidget *field_, QWidget *button_, int maxLength_)
		: QFrame(field_, Qt::Popup),
		  field(field_),
		  smiley(button_),
		  maxLength(maxLength_)
	{
		setObjectName(QStringLiteral("dragoncastEmojiPicker"));
		setAttribute(Qt::WA_DeleteOnClose);
		setFrameShape(QFrame::StyledPanel);

		auto *layout = new QVBoxLayout(this);
		layout->setContentsMargins(6, 6, 6, 6);
		layout->setSpacing(4);

		search = new QLineEdit(this);
		search->setPlaceholderText(T("Emoji.Search"));
		search->setClearButtonEnabled(true);
		search->installEventFilter(this);
		layout->addWidget(search);

		recent = LoadRecent();
		tabs = new QButtonGroup(this);
		auto *tabRow = new QHBoxLayout();
		tabRow->setSpacing(0);
		AddTab(tabRow, RecentTab, QStringLiteral("🕘"), T("Emoji.Recent"));
		const EmojiList &all = EmojiList::Get();
		for (int i = 0; i < all.categories.size(); i++)
			AddTab(tabRow, i, all.categories[i].icon,
			       T(QByteArray("Emoji.").append(all.categories[i].key.toLatin1()).constData()));
		layout->addLayout(tabRow);

		list = new QListWidget(this);
		list->setViewMode(QListView::IconMode);
		list->setMovement(QListView::Static);
		list->setResizeMode(QListView::Adjust);
		list->setUniformItemSizes(true);
		list->setSpacing(0);
		list->setGridSize(QSize(CellSize, CellSize));
		list->setItemDelegate(new EmojiDelegate(list));
		list->setMouseTracking(true);
		list->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
		list->setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOn);
		list->setFrameShape(QFrame::NoFrame);
		list->setStyleSheet(QStringLiteral("QListWidget { padding: 0; }"));
		list->installEventFilter(this);
		layout->addWidget(list);

		note = new QLabel(this);
		note->setTextFormat(Qt::PlainText);
		layout->addWidget(note);

		connect(search, &QLineEdit::textChanged, this, [this]() { Fill(); });
		connect(tabs, &QButtonGroup::idClicked, this, [this](int id) {
			/* A category ends the search */
			tab = id;
			const QSignalBlocker block(search);
			search->clear();
			Fill();
			search->setFocus();
		});
		connect(list, &QListWidget::itemClicked, this,
			[this](QListWidgetItem *item) { Insert(item->data(Qt::UserRole).toString()); });
		connect(list, &QListWidget::itemEntered, this, [this](QListWidgetItem *item) { ShowName(item); });
		connect(list, &QListWidget::currentItemChanged, this, [this](QListWidgetItem *item) {
			if (item && list->hasFocus())
				ShowName(item);
		});

		tab = recent.isEmpty() ? 0 : RecentTab;
		Fill();
	}

	void Open()
	{
		ensurePolished();
		list->setFixedSize(Columns * CellSize + list->verticalScrollBar()->sizeHint().width() + 4,
				   Rows * CellSize + 2);
		adjustSize();
		/* Below the field, at its right end; above it when there is no room */
		const QPoint below = field->mapToGlobal(QPoint(field->width() - width(), field->height() + 2));
		const QPoint above = field->mapToGlobal(QPoint(0, -height() - 2));
		const QRect room = field->screen()->availableGeometry();
		QPoint pos = below;
		if (pos.y() + height() > room.bottom() && above.y() >= room.top())
			pos.setY(above.y());
		pos.setX(std::clamp(pos.x(), room.left(), std::max(room.left(), room.right() - width())));
		pos.setY(std::clamp(pos.y(), room.top(), std::max(room.top(), room.bottom() - height())));
		move(pos);
		show();
		search->setFocus();
	}

protected:
	void mousePressEvent(QMouseEvent *event) override
	{
		/* The press that closes the list must not open it again right away */
		const QPoint pos = event->globalPosition().toPoint();
		if (!rect().contains(event->position().toPoint()))
			setAttribute(Qt::WA_NoMouseReplay,
				     smiley && smiley->rect().contains(smiley->mapFromGlobal(pos)));
		QFrame::mousePressEvent(event);
	}

	bool eventFilter(QObject *object, QEvent *event) override
	{
		if (event->type() != QEvent::KeyPress)
			return QFrame::eventFilter(object, event);
		const int key = static_cast<QKeyEvent *>(event)->key();
		const bool enter = key == Qt::Key_Return || key == Qt::Key_Enter;
		if (object == search) {
			if (key == Qt::Key_Down && list->count() > 0) {
				list->setFocus();
				list->setCurrentRow(0);
				return true;
			}
			/* Enter takes the first one found */
			if (enter) {
				if (!search->text().trimmed().isEmpty() && list->count() > 0) {
					Insert(list->item(0)->data(Qt::UserRole).toString());
					close();
				}
				return true;
			}
		} else if (object == list) {
			if (enter) {
				if (list->currentItem()) {
					Insert(list->currentItem()->data(Qt::UserRole).toString());
					close();
				}
				return true;
			}
			if (key == Qt::Key_Up && list->currentRow() < Columns) {
				list->setCurrentRow(-1);
				search->setFocus();
				return true;
			}
		}
		return QFrame::eventFilter(object, event);
	}

private:
	static const int RecentTab = 1000;
	static const int NoMatch = 3;

	void AddTab(QHBoxLayout *row, int id, const QString &icon, const QString &name)
	{
		auto *button = new QToolButton(this);
		button->setCheckable(true);
		button->setAutoRaise(true);
		button->setIcon(QIcon(EmojiPixmap(icon, 22, devicePixelRatioF())));
		button->setIconSize(QSize(22, 22));
		button->setToolTip(name);
		button->setAccessibleName(name);
		button->setFocusPolicy(Qt::NoFocus);
		button->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
		tabs->addButton(button, id);
		row->addWidget(button);
	}

	void Add(const Emoji &e)
	{
		auto *item = new QListWidgetItem(list);
		item->setData(Qt::UserRole, e.text);
		item->setData(Qt::AccessibleTextRole, e.name);
		item->setData(Qt::UserRole + 1, e.name);
	}

	void Fill()
	{
		list->clear();
		const EmojiList &all = EmojiList::Get();
		const QStringList wanted = search->text().toLower().split(QLatin1Char(' '), Qt::SkipEmptyParts);
		/* The search goes through all categories: none is marked meanwhile */
		tabs->setExclusive(false);
		for (QAbstractButton *b : tabs->buttons())
			b->setChecked(wanted.isEmpty() && tabs->id(b) == tab);
		tabs->setExclusive(true);
		if (!wanted.isEmpty()) {
			/* The word itself first, then words that start like it, then the rest */
			for (int rank = 0; rank < NoMatch; rank++)
				for (const Emoji &e : all.emojis)
					if (Rank(e, wanted) == rank)
						Add(e);
		} else if (tab == RecentTab) {
			for (const QString &text : recent)
				if (const Emoji *e = all.Find(text))
					Add(*e);
		} else {
			for (const Emoji &e : all.emojis)
				if (e.category == tab)
					Add(e);
		}
		list->scrollToTop();
		if (list->count() > 0)
			note->setText(T("Emoji.Hint"));
		else
			note->setText(wanted.isEmpty() ? T("Emoji.NoRecent") : T("Emoji.None"));
	}

	/* 0: every search word is a word of the emoji, 1: starts one, 2: is part of one */
	static int Rank(const Emoji &e, const QStringList &wanted)
	{
		int worst = 0;
		for (const QString &text : wanted) {
			int best = NoMatch;
			for (const QString &word : e.words)
				best = std::min(best, word == text            ? 0
						      : word.startsWith(text) ? 1
						      : word.contains(text)   ? 2
									      : NoMatch);
			worst = std::max(worst, best);
		}
		return worst;
	}

	void ShowName(const QListWidgetItem *item) { note->setText(item->data(Qt::UserRole + 1).toString()); }

	void Insert(const QString &emoji)
	{
		auto *line = qobject_cast<QLineEdit *>(field);
		auto *lines = qobject_cast<QPlainTextEdit *>(field);
		/* Half an emoji would be a broken character */
		if ((line ? line->text() : lines->toPlainText()).size() + emoji.size() > maxLength) {
			note->setText(T("Emoji.TooLong"));
			return;
		}
		/* Never replace the text: a field entered with Tab is all selected */
		if (line) {
			if (line->hasSelectedText()) {
				const int end = line->selectionEnd();
				line->deselect();
				line->setCursorPosition(end);
			}
			line->insert(emoji);
		} else {
			QTextCursor cursor = lines->textCursor();
			cursor.setPosition(cursor.selectionEnd());
			cursor.insertText(emoji);
			lines->setTextCursor(cursor);
		}
		if (const Emoji *e = EmojiList::Get().Find(emoji))
			note->setText(e->name);
		recent.removeAll(emoji);
		recent.prepend(emoji);
		recent = recent.mid(0, RecentMax);
		SaveRecent(recent);
	}

	/* QLineEdit or QPlainTextEdit */
	QWidget *field;
	QPointer<QWidget> smiley;
	int maxLength;
	QLineEdit *search;
	QButtonGroup *tabs;
	QListWidget *list;
	QLabel *note;
	QStringList recent;
	int tab = 0;
};

void AddEmojiPicker(QLineEdit *field)
{
	QAction *action =
		field->addAction(QIcon(EmojiPixmap(QStringLiteral("😀"), 32, 1.0)), QLineEdit::TrailingPosition);
	action->setToolTip(T("Emoji.Insert"));
	QObject::connect(action, &QAction::triggered, field, [field, action]() {
		QWidget *button = nullptr;
		for (QToolButton *b : field->findChildren<QToolButton *>())
			if (b->defaultAction() == action)
				button = b;
		(new EmojiPicker(field, button, field->maxLength()))->Open();
	});
}

void AddEmojiPicker(QPlainTextEdit *field, QToolButton *button, int maxLength)
{
	button->setIcon(QIcon(EmojiPixmap(QStringLiteral("😀"), 32, 1.0)));
	button->setAutoRaise(true);
	button->setToolTip(T("Emoji.Insert"));
	QObject::connect(button, &QToolButton::clicked, field,
			 [field, button, maxLength]() { (new EmojiPicker(field, button, maxLength))->Open(); });
}
