/*
DragonCast - multistreaming plugin for OBS Studio
Copyright (C) 2026 RedDragonNode

This program is free software; you can redistribute it and/or modify
it under the terms of the GNU General Public License as published by
the Free Software Foundation; either version 2 of the License, or
(at your option) any later version.
*/

#include "stream-info-editor.hpp"
#include "accounts.hpp"
#include "chat-docks.hpp"
#include "chat-hub.hpp"
#include "emoji-picker.hpp"
#include "net-http.hpp"
#include "streamerbot.hpp"

#include <obs-frontend-api.h>
#include <obs-module.h>
#include <plugin-support.h>

#include <QAbstractItemView>
#include <QCheckBox>
#include <QClipboard>
#include <QComboBox>
#include <QCompleter>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QFormLayout>
#include <QFrame>
#include <QGridLayout>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QHash>
#include <QInputDialog>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QMessageBox>
#include <QPixmap>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QRegularExpression>
#include <QSaveFile>
#include <QSet>
#include <QStandardItemModel>
#include <QTimer>
#include <QToolButton>
#include <QVBoxLayout>
#include <QWheelEvent>

#include <algorithm>

static QString T(const char *key)
{
	return QString::fromUtf8(obs_module_text(key));
}

static QString Esc(const QString &text)
{
	return text.toHtmlEscaped();
}

static const char *Privacies[] = {"public", "unlisted", "private"};

QString PrivacyName(const QString &privacy)
{
	if (privacy == QLatin1String("public"))
		return T("Info.PrivacyPublic");
	if (privacy == QLatin1String("unlisted"))
		return T("Info.PrivacyUnlisted");
	if (privacy == QLatin1String("private"))
		return T("Info.PrivacyPrivate");
	return QString();
}

/* Decides who sees a stream: scrolling the dock must not change it by accident */
class SteadyComboBox : public QComboBox {
public:
	using QComboBox::QComboBox;

protected:
	void wheelEvent(QWheelEvent *event) override { event->ignore(); }
};

static const char *PlatformKeys[PlatformCount] = {"twitch", "youtube", "kick"};
static const int RecentMax = 12;
static const int SearchDelayMs = 350;
static const int SuggestionMax = 30;
static const int SaveFieldsMs = 1000;
/* New YouTube streams: remembered ones, and tries per stream */
static const int HandledMax = 30;
static const int AutoPrivacyTries = 3;
static const int YouTubeTitleMax = 100;
static const int YouTubeDescriptionMax = 5000;

/* ---- Saved per OBS profile: favourites, recent categories, presets ---- */

struct CategoryEntry {
	QString name;
	/* Twitch category id and box art, when it came from a search */
	QString id;
	QString boxArt;

	QJsonObject Json() const
	{
		QJsonObject o{{QStringLiteral("name"), name}};
		if (!id.isEmpty())
			o.insert(QStringLiteral("id"), id);
		if (!boxArt.isEmpty())
			o.insert(QStringLiteral("boxArt"), boxArt);
		return o;
	}
	static CategoryEntry From(const QJsonObject &o)
	{
		return {o.value(QStringLiteral("name")).toString().trimmed(), o.value(QStringLiteral("id")).toString(),
			o.value(QStringLiteral("boxArt")).toString()};
	}
};

struct InfoPreset {
	QString name;
	QString title;
	CategoryEntry category;
	QString youtubeCategory;
	QString youtubePrivacy;
	QString youtubeDescription;
	/* YouTube takes the title of Twitch and Kick, instead of ownTitles */
	bool youtubeSameTitle = true;
	QString ownTitles[PlatformCount];
	bool platforms[PlatformCount] = {true, true, true};

	QJsonObject Json() const
	{
		QJsonObject own, on;
		for (int i = 0; i < PlatformCount; i++) {
			const QString key = QString::fromLatin1(PlatformKeys[i]);
			if (!ownTitles[i].trimmed().isEmpty())
				own.insert(key, ownTitles[i]);
			on.insert(key, platforms[i]);
		}
		return {{QStringLiteral("name"), name},
			{QStringLiteral("title"), title},
			{QStringLiteral("category"), category.Json()},
			{QStringLiteral("youtubeCategory"), youtubeCategory},
			{QStringLiteral("youtubePrivacy"), youtubePrivacy},
			{QStringLiteral("youtubeDescription"), youtubeDescription},
			{QStringLiteral("youtubeSameTitle"), youtubeSameTitle},
			{QStringLiteral("ownTitles"), own},
			{QStringLiteral("platforms"), on}};
	}
	static InfoPreset From(const QJsonObject &o)
	{
		InfoPreset p;
		p.name = o.value(QStringLiteral("name")).toString().trimmed();
		p.title = o.value(QStringLiteral("title")).toString();
		p.category = CategoryEntry::From(o.value(QStringLiteral("category")).toObject());
		p.youtubeCategory = o.value(QStringLiteral("youtubeCategory")).toString();
		p.youtubePrivacy = o.value(QStringLiteral("youtubePrivacy")).toString();
		const QJsonObject own = o.value(QStringLiteral("ownTitles")).toObject();
		const QJsonObject on = o.value(QStringLiteral("platforms")).toObject();
		for (int i = 0; i < PlatformCount; i++) {
			const QString key = QString::fromLatin1(PlatformKeys[i]);
			p.ownTitles[i] = own.value(key).toString();
			p.platforms[i] = on.value(key).toBool(true);
		}
		p.youtubeDescription = o.value(QStringLiteral("youtubeDescription")).toString();
		/* Before YouTube had its own part: no title of its own meant the common one */
		p.youtubeSameTitle = o.value(QStringLiteral("youtubeSameTitle"))
					     .toBool(p.platforms[PlatformYouTube] &&
						     p.ownTitles[PlatformYouTube].trimmed().isEmpty());
		return p;
	}
};

struct InfoStore {
	QList<CategoryEntry> favourites;
	QList<CategoryEntry> recent;
	QList<InfoPreset> presets;
	/* Visibility every new YouTube stream gets once (empty: left alone), and
	 * the streams that are done, so a later change by hand stays */
	QString autoPrivacy;
	QStringList autoHandled;
	/* What is in the fields, so they are the same after a restart */
	QJsonObject fields;
	/* The YouTube stream that waits, see StreamerBot::WaitingBroadcast */
	QJsonObject waitingBroadcast;

	static QString File()
	{
		char *dir = obs_frontend_get_current_profile_path();
		const QString file =
			dir ? QDir(QString::fromUtf8(dir)).filePath(QStringLiteral("dragoncast-streaminfo.json"))
			    : QString();
		bfree(dir);
		return file;
	}

	static QList<CategoryEntry> Entries(const QJsonArray &array)
	{
		QList<CategoryEntry> list;
		for (const QJsonValue &v : array) {
			const CategoryEntry e = CategoryEntry::From(v.toObject());
			if (!e.name.isEmpty())
				list.append(e);
		}
		return list;
	}

	static QJsonArray Array(const QList<CategoryEntry> &list)
	{
		QJsonArray array;
		for (const CategoryEntry &e : list)
			array.append(e.Json());
		return array;
	}

	void Load()
	{
		favourites.clear();
		recent.clear();
		presets.clear();
		autoPrivacy.clear();
		autoHandled.clear();
		fields = QJsonObject();
		waitingBroadcast = QJsonObject();
		QFile file(File());
		if (!file.open(QIODevice::ReadOnly))
			return;
		const QJsonObject root = QJsonDocument::fromJson(file.readAll()).object();
		favourites = Entries(root.value(QStringLiteral("favourites")).toArray());
		recent = Entries(root.value(QStringLiteral("recent")).toArray());
		const QJsonObject newStreams = root.value(QStringLiteral("newYouTubeStreams")).toObject();
		autoPrivacy = newStreams.value(QStringLiteral("privacy")).toString();
		if (PrivacyName(autoPrivacy).isEmpty())
			autoPrivacy.clear();
		for (const QJsonValue &v : newStreams.value(QStringLiteral("handled")).toArray())
			autoHandled.append(v.toString());
		fields = root.value(QStringLiteral("fields")).toObject();
		waitingBroadcast = root.value(QStringLiteral("waitingYouTubeStream")).toObject();
		for (const QJsonValue &v : root.value(QStringLiteral("presets")).toArray()) {
			const InfoPreset p = InfoPreset::From(v.toObject());
			if (p.name.isEmpty())
				continue;
			presets.append(p);
		}
	}

	void Save(const QString &path = File()) const
	{
		if (path.isEmpty())
			return;
		QJsonArray presetArray;
		for (const InfoPreset &p : presets)
			presetArray.append(p.Json());
		const QJsonObject root{
			{QStringLiteral("favourites"), Array(favourites)},
			{QStringLiteral("recent"), Array(recent)},
			{QStringLiteral("presets"), presetArray},
			{QStringLiteral("fields"), fields},
			{QStringLiteral("waitingYouTubeStream"), waitingBroadcast},
			{QStringLiteral("newYouTubeStreams"),
			 QJsonObject{{QStringLiteral("privacy"), autoPrivacy},
				     {QStringLiteral("handled"), QJsonArray::fromStringList(autoHandled)}}}};
		QSaveFile file(path);
		if (!file.open(QIODevice::WriteOnly)) {
			obs_log(LOG_WARNING, "could not save %s", path.toUtf8().constData());
			return;
		}
		file.write(QJsonDocument(root).toJson(QJsonDocument::Indented));
		if (!file.commit())
			obs_log(LOG_WARNING, "could not save %s", path.toUtf8().constData());
	}
};

static int IndexOf(const QList<CategoryEntry> &list, const QString &name)
{
	for (int i = 0; i < list.size(); i++)
		if (list[i].name.compare(name.trimmed(), Qt::CaseInsensitive) == 0)
			return i;
	return -1;
}

/* Box art comes from Twitch's own image server only */
static QString BoxArtUrl(QString url)
{
	url.replace(QStringLiteral("{width}"), QStringLiteral("52"))
		.replace(QStringLiteral("{height}"), QStringLiteral("72"));
	return url.startsWith(QLatin1String("https://static-cdn.jtvnw.net/")) ? url : QString();
}

static QHash<QString, QPixmap> &BoxArts()
{
	static QHash<QString, QPixmap> cache;
	return cache;
}

/* ---- The editor ---- */

struct AutoRequest {
	QString broadcast;
	QString privacy;
};

class StreamInfoEditor : public QFrame {
public:
	StreamInfoEditor(QWidget *parent, QWidget *youtubeState) : QFrame(parent)
	{
		setFrameShape(QFrame::NoFrame);
		auto *outer = new QVBoxLayout(this);
		outer->setContentsMargins(0, 6, 0, 0);
		outer->setSpacing(4);

		top = new QVBoxLayout();
		top->setSpacing(6);
		outer->addLayout(top);

		/* The action is not in Streamer.bot yet, or an older version is */
		missing = new QWidget(this);
		auto *missingLayout = new QVBoxLayout(missing);
		missingLayout->setContentsMargins(0, 0, 0, 0);
		missingText = new QLabel(missing);
		missingText->setWordWrap(true);
		missingLayout->addWidget(missingText);
		auto *missingButtons = new QHBoxLayout();
		auto *copy = new QPushButton(T("Info.CopyImport"), missing);
		auto *check = new QPushButton(T("Info.CheckAgain"), missing);
		missingButtons->addWidget(copy);
		missingButtons->addWidget(check);
		missingButtons->addStretch(1);
		missingLayout->addLayout(missingButtons);
		copied = new QLabel(missing);
		copied->setWordWrap(true);
		copied->setStyleSheet(QStringLiteral("color: #7ccf7c;"));
		copied->hide();
		missingLayout->addWidget(copied);
		top->addWidget(missing);

		noPlatform = new QLabel(T("Info.NoPlatform"), this);
		noPlatform->setWordWrap(true);
		top->addWidget(noPlatform);

		/* Presets: both parts below under one name */
		presetBar = new QWidget(this);
		auto *presetRow = new QHBoxLayout(presetBar);
		presetRow->setContentsMargins(0, 0, 0, 0);
		presetBox = new QComboBox(presetBar);
		presetBox->setToolTip(T("Info.PresetTip"));
		presetSave = new QPushButton(T("Info.PresetSave"), presetBar);
		presetSave->setToolTip(T("Info.PresetTip"));
		presetDelete = new QPushButton(T("Info.PresetDelete"), presetBar);
		presetRow->addWidget(new QLabel(T("Info.Preset"), presetBar));
		presetRow->addWidget(presetBox, 1);
		presetRow->addWidget(presetSave);
		presetRow->addWidget(presetDelete);
		top->addWidget(presetBar);

		toggle = AddPart(outer, T("Info.Edit"), body);
		auto *layout = static_cast<QVBoxLayout *>(body->layout());

		form = new QWidget(body);
		auto *formLayout = new QFormLayout(form);
		formLayout->setContentsMargins(0, 0, 0, 0);

		auto *titleRow = new QHBoxLayout();
		title = new QLineEdit(form);
		title->setClearButtonEnabled(true);
		AddEmojiPicker(title);
		counter = new QLabel(form);
		counter->setMinimumWidth(counter->fontMetrics().horizontalAdvance(QStringLiteral("000 / 000")));
		counter->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
		titleRow->addWidget(title, 1);
		titleRow->addWidget(counter);
		formLayout->addRow(T("Info.Title"), titleRow);

		/* Category: suggestions from favourites, recent ones and Twitch's search */
		auto *categoryRow = new QHBoxLayout();
		category = new QLineEdit(form);
		category->setClearButtonEnabled(true);
		suggestions = new QStandardItemModel(this);
		completer = new QCompleter(suggestions, this);
		completer->setCompletionMode(QCompleter::UnfilteredPopupCompletion);
		completer->setCaseSensitivity(Qt::CaseInsensitive);
		completer->setMaxVisibleItems(12);
		completer->popup()->setIconSize(QSize(18, 24));
		category->setCompleter(completer);
		favourite = new QToolButton(form);
		favourite->setAutoRaise(true);
		listButton = new QToolButton(form);
		listButton->setAutoRaise(true);
		listButton->setArrowType(Qt::DownArrow);
		listButton->setPopupMode(QToolButton::InstantPopup);
		listButton->setToolTip(T("Info.CategoryList"));
		listButton->setStyleSheet(QStringLiteral("QToolButton::menu-indicator { image: none; }"));
		listMenu = new QMenu(listButton);
		listButton->setMenu(listMenu);
		categoryRow->addWidget(category, 1);
		categoryRow->addWidget(favourite);
		categoryRow->addWidget(listButton);
		formLayout->addRow(T("Info.Category"), categoryRow);
		searchNote = new QLabel(form);
		searchNote->setWordWrap(true);
		searchNote->setStyleSheet(QStringLiteral("color: #aaa;"));
		searchNote->hide();
		formLayout->addRow(QString(), searchNote);
		searchTimer.setSingleShot(true);
		searchTimer.setInterval(SearchDelayMs);

		layout->addWidget(form);

		/* One row per platform: tick and an optional title of its own */
		platformBox = new QWidget(body);
		auto *grid = new QGridLayout(platformBox);
		grid->setContentsMargins(0, 0, 0, 0);
		grid->setHorizontalSpacing(8);
		for (int p : TopPlatforms) {
			const int row = grid->rowCount();
			ticks[p] = new QCheckBox(AccountManager::Name(p), platformBox);
			ticks[p]->setChecked(true);
			ticks[p]->setStyleSheet(QStringLiteral("QCheckBox { color: %1; font-weight: bold; }")
							.arg(AccountManager::Color(p).lighter(130).name()));
			ownTitles[p] = new QLineEdit(platformBox);
			ownTitles[p]->setClearButtonEnabled(true);
			ownTitles[p]->setPlaceholderText(T("Info.OwnTitle"));
			AddEmojiPicker(ownTitles[p]);
			if (Limit(p) > 0)
				ownTitles[p]->setMaxLength(Limit(p));
			grid->addWidget(ticks[p], row, 0);
			grid->addWidget(ownTitles[p], row, 1);
			connect(ticks[p], &QCheckBox::toggled, this, [this]() { UpdateState(); });
			connect(ownTitles[p], &QLineEdit::textChanged, this, [this]() { UpdateState(); });
		}
		grid->setColumnStretch(1, 1);
		layout->addWidget(platformBox);

		auto *buttons = new QHBoxLayout();
		takeCurrent = new QPushButton(T("Info.TakeCurrent"), body);
		apply = new QPushButton(T("Info.Apply"), body);
		apply->setDefault(true);
		buttons->addWidget(takeCurrent);
		buttons->addStretch(1);
		buttons->addWidget(apply);
		layout->addLayout(buttons);

		result = AddResult(body);

		CreateYouTubePart(outer, youtubeState);

		connect(title, &QLineEdit::textChanged, this, [this]() { UpdateState(); });
		connect(title, &QLineEdit::returnPressed, this, [this]() { Apply(); });
		connect(category, &QLineEdit::textChanged, this, [this]() { UpdateState(); });
		connect(category, &QLineEdit::textEdited, this, [this]() {
			Suggest();
			searchTimer.start();
		});
		connect(&searchTimer, &QTimer::timeout, this, [this]() { Search(); });
		connect(completer, qOverload<const QString &>(&QCompleter::activated), this,
			[this]() { UpdateState(); });
		connect(favourite, &QToolButton::clicked, this, [this]() { ToggleFavourite(); });
		connect(listMenu, &QMenu::aboutToShow, this, [this]() { FillListMenu(); });
		connect(presetBox, &QComboBox::activated, this, [this](int index) { UsePreset(index); });
		connect(presetSave, &QPushButton::clicked, this, [this]() { SavePreset(); });
		connect(presetDelete, &QPushButton::clicked, this, [this]() { DeletePreset(); });
		connect(copy, &QPushButton::clicked, this, [this]() { CopyImport(); });
		connect(check, &QPushButton::clicked, this, []() { StreamerBot::Instance()->CheckAction(); });
		connect(takeCurrent, &QPushButton::clicked, this, [this]() { TakeCurrent(); });
		connect(apply, &QPushButton::clicked, this, [this]() { Apply(); });

		StreamerBot *bot = StreamerBot::Instance();
		connect(bot, &StreamerBot::ActionChanged, this, [this]() { UpdateState(); });
		connect(bot, &StreamerBot::StatusChanged, this, [this]() { UpdateState(); });
		connect(ChatHub::Instance(), &ChatHub::InfoChanged, this, [this]() { UpdateState(); });
		/* Emitted on a profile switch too: each profile keeps its own lists */
		connect(AccountManager::Instance(), &AccountManager::StreamerBotChanged, this, [this]() {
			if (storeFile != InfoStore::File())
				LoadStore();
		});
		connect(bot, &StreamerBot::InfoChangeResult, this,
			[this](const QString &id, const QJsonObject &results) {
				if (autoRequests.contains(id)) {
					OnAutoPrivacy(autoRequests.take(id), results);
					return;
				}
				if (id != requestId)
					return;
				requestId.clear();
				ShowResults(results, youtubeRequest ? youtubeResult : result);
				Remember(results);
				RememberPrivacy(results);
				UpdateState();
			});
		connect(bot, &StreamerBot::InfoChangeFailed, this, [this](const QString &id, const QString &error) {
			autoRequests.remove(id);
			if (id != requestId)
				return;
			requestId.clear();
			(youtubeRequest ? youtubeResult : result)
				->setText(QStringLiteral("<span style=\"color:#ff6060\">%1</span>").arg(Esc(error)));
			UpdateState();
		});
		connect(bot, &StreamerBot::BroadcastReported, this, &StreamInfoEditor::OnBroadcast);
		connect(bot, &StreamerBot::CategoriesFound, this,
			[this](const QString &id, const QString &query, const QJsonArray &found, const QString &error) {
				if (id != searchId)
					return;
				searchId.clear();
				OnFound(query, found, error);
			});

		saveTimer.setSingleShot(true);
		saveTimer.setInterval(SaveFieldsMs);
		connect(&saveTimer, &QTimer::timeout, this, [this]() { SaveFields(); });
		for (QToolButton *button : {toggle, youtubeToggle})
			connect(button, &QToolButton::toggled, this, [this]() { UpdateState(); });
		obs_frontend_add_event_callback(OnFrontendEvent, this);

		LoadStore();
	}

	~StreamInfoEditor() override { obs_frontend_remove_event_callback(OnFrontendEvent, this); }

private:
	/* OBS closes: what was typed in the last second too */
	static void OnFrontendEvent(enum obs_frontend_event event, void *data)
	{
		if (event == OBS_FRONTEND_EVENT_EXIT)
			static_cast<StreamInfoEditor *>(data)->SaveFields();
	}

	/* The platforms of the upper part; YouTube has its own */
	static constexpr int TopPlatforms[] = {PlatformTwitch, PlatformKick};

	/* A heading that folds the part below it, with a button beside it if there is one */
	QToolButton *AddPart(QVBoxLayout *outer, const QString &heading, QWidget *&part, QWidget *beside = nullptr)
	{
		auto *button = new QToolButton(this);
		button->setText(heading);
		button->setCheckable(true);
		button->setChecked(true);
		button->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
		button->setArrowType(Qt::DownArrow);
		button->setAutoRaise(true);
		button->setStyleSheet(QStringLiteral("QToolButton { font-weight: bold; border: none; }"));
		if (beside) {
			auto *row = new QHBoxLayout();
			row->setSpacing(8);
			row->addWidget(button);
			row->addWidget(beside);
			row->addStretch(1);
			outer->addLayout(row);
		} else {
			outer->addWidget(button);
		}
		part = new QWidget(this);
		auto *layout = new QVBoxLayout(part);
		layout->setContentsMargins(0, 0, 0, 0);
		layout->setSpacing(6);
		outer->addWidget(part);
		QWidget *content = part;
		connect(button, &QToolButton::toggled, content, [button, content](bool on) {
			content->setVisible(on);
			button->setArrowType(on ? Qt::DownArrow : Qt::RightArrow);
		});
		return button;
	}

	static QLabel *AddResult(QWidget *part)
	{
		auto *label = new QLabel(part);
		label->setWordWrap(true);
		label->setTextFormat(Qt::RichText);
		label->setTextInteractionFlags(Qt::TextSelectableByMouse);
		part->layout()->addWidget(label);
		return label;
	}

	static QLabel *Counter(QWidget *parent, const QString &widest)
	{
		auto *label = new QLabel(parent);
		label->setMinimumWidth(label->fontMetrics().horizontalAdvance(widest));
		label->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
		return label;
	}

	static void ShowCount(QLabel *label, qsizetype length, int limit)
	{
		label->setText(limit > 0 ? QStringLiteral("%1 / %2").arg(length).arg(limit) : QString::number(length));
		label->setStyleSheet(limit > 0 && length > limit ? QStringLiteral("color: #ff6060; font-weight: bold;")
								 : QString());
	}

	void CreateYouTubePart(QVBoxLayout *outer, QWidget *state)
	{
		youtubePart = new QWidget(this);
		auto *partLayout = new QVBoxLayout(youtubePart);
		partLayout->setContentsMargins(0, 8, 0, 0);
		partLayout->setSpacing(4);
		auto *line = new QFrame(youtubePart);
		line->setFrameShape(QFrame::HLine);
		line->setStyleSheet(QStringLiteral("color: #555;"));
		partLayout->addWidget(line);
		partLayout->addWidget(state);
		QWidget *part = nullptr;
		auto *studio = new QPushButton(T("Info.StudioDock"), youtubePart);
		studio->setToolTip(T("Info.StudioDockTip"));
		youtubeToggle = AddPart(partLayout, T("Info.EditYouTube"), part, studio);
		outer->addWidget(youtubePart);

		youtubeForm = new QWidget(part);
		auto *form = new QFormLayout(youtubeForm);
		form->setContentsMargins(0, 0, 0, 0);

		auto *titleRow = new QHBoxLayout();
		youtubeTitle = new QLineEdit(youtubeForm);
		youtubeTitle->setClearButtonEnabled(true);
		youtubeTitle->setPlaceholderText(T("Info.EmptyUnchanged"));
		AddEmojiPicker(youtubeTitle);
		youtubeCounter = Counter(youtubeForm, QStringLiteral("0000 / 0000"));
		titleRow->addWidget(youtubeTitle, 1);
		titleRow->addWidget(youtubeCounter);
		form->addRow(T("Info.Title"), titleRow);
		sameTitle = new QCheckBox(T("Info.SameTitle"), youtubeForm);
		sameTitle->setToolTip(T("Info.SameTitleTip"));
		sameTitle->setChecked(true);
		form->addRow(QString(), sameTitle);

		auto *descriptionRow = new QHBoxLayout();
		description = new QPlainTextEdit(youtubeForm);
		description->setTabChangesFocus(true);
		description->setPlaceholderText(T("Info.EmptyUnchanged"));
		description->setFixedHeight(description->fontMetrics().lineSpacing() * 5 + 16);
		auto *descriptionSide = new QVBoxLayout();
		auto *smiley = new QToolButton(youtubeForm);
		AddEmojiPicker(description, smiley, YouTubeDescriptionMax);
		descriptionCounter = Counter(youtubeForm, QStringLiteral("0000 / 0000"));
		descriptionSide->addWidget(smiley, 0, Qt::AlignRight);
		descriptionSide->addStretch(1);
		descriptionSide->addWidget(descriptionCounter);
		descriptionRow->addWidget(description, 1);
		descriptionRow->addLayout(descriptionSide);
		form->addRow(T("Info.Description"), descriptionRow);
		characterNote = new QLabel(T("Info.YouTubeCharacters"), youtubeForm);
		characterNote->setWordWrap(true);
		characterNote->setStyleSheet(QStringLiteral("color: #ffc040;"));
		form->addRow(QString(), characterNote);

		/* Visibility of the current stream, and of every new one */
		youtubePrivacy = new SteadyComboBox(youtubeForm);
		youtubePrivacy->addItem(T("Info.Unchanged"), QString());
		autoPrivacy = new SteadyComboBox(youtubeForm);
		autoPrivacy->addItem(T("Info.AutoPrivacyOff"), QString());
		for (const char *privacy : Privacies) {
			const QString value = QString::fromLatin1(privacy);
			youtubePrivacy->addItem(PrivacyName(value), value);
			autoPrivacy->addItem(T("Info.AutoPrivacyAlways").arg(PrivacyName(value)), value);
		}
		form->addRow(T("Info.Privacy"), youtubePrivacy);
		form->addRow(T("Info.AutoPrivacy"), autoPrivacy);
		autoPrivacyNote = new QLabel(T("Info.AutoPrivacyNote"), youtubeForm);
		autoPrivacyNote->setWordWrap(true);
		autoPrivacyNote->setStyleSheet(QStringLiteral("color: #aaa;"));
		form->addRow(QString(), autoPrivacyNote);

		youtubeCategory = new SteadyComboBox(youtubeForm);
		youtubeCategory->addItem(T("Info.Unchanged"), QString());
		/* Names as YouTube's API knows them (Streamer.bot sets the category by name) */
		for (const char *name :
		     {"Gaming", "Entertainment", "People & Blogs", "Music", "Education", "Science & Technology",
		      "Howto & Style", "Comedy", "Sports", "Film & Animation", "Autos & Vehicles", "Pets & Animals",
		      "Travel & Events", "News & Politics", "Nonprofits & Activism"})
			youtubeCategory->addItem(QString::fromUtf8(name), QString::fromUtf8(name));
		form->addRow(T("Info.Category"), youtubeCategory);
		part->layout()->addWidget(youtubeForm);

		/* What neither Streamer.bot nor (partly) YouTube's API can change */
		auto *studioNote = new QLabel(T("Info.StudioNote"), part);
		studioNote->setWordWrap(true);
		studioNote->setStyleSheet(QStringLiteral("color: #aaa;"));
		part->layout()->addWidget(studioNote);

		auto *buttons = new QHBoxLayout();
		youtubeTakeCurrent = new QPushButton(T("Info.TakeCurrent"), part);
		youtubeApply = new QPushButton(T("Info.ApplyYouTube"), part);
		buttons->addWidget(youtubeTakeCurrent);
		buttons->addStretch(1);
		buttons->addWidget(youtubeApply);
		static_cast<QVBoxLayout *>(part->layout())->addLayout(buttons);
		youtubeResult = AddResult(part);

		connect(youtubeTitle, &QLineEdit::textEdited, this, [this]() {
			mirrored = false;
			UpdateState();
		});
		connect(youtubeTitle, &QLineEdit::textChanged, this, [this]() { UpdateState(); });
		connect(youtubeTitle, &QLineEdit::returnPressed, this, [this]() { ApplyYouTube(); });
		connect(sameTitle, &QCheckBox::toggled, this, [this](bool on) {
			/* The title of its own comes back when the tick goes */
			if (on)
				keptTitle = youtubeTitle->text();
			mirrored = false;
			if (!on && !keptTitle.isEmpty())
				youtubeTitle->setText(keptTitle);
			UpdateState();
		});
		connect(description, &QPlainTextEdit::textChanged, this, [this]() { UpdateState(); });
		connect(youtubePrivacy, &QComboBox::currentIndexChanged, this, [this]() { UpdateState(); });
		connect(youtubeCategory, &QComboBox::currentIndexChanged, this, [this]() { UpdateState(); });
		connect(autoPrivacy, &QComboBox::activated, this, [this]() { SetAutoPrivacy(); });
		connect(studio, &QPushButton::clicked, this, []() { OpenYouTubeStudioDock(); });
		connect(youtubeTakeCurrent, &QPushButton::clicked, this, [this]() { TakeCurrentYouTube(); });
		connect(youtubeApply, &QPushButton::clicked, this, [this]() { ApplyYouTube(); });
	}

	/* Longest title a platform takes (0: no limit known) */
	static int Limit(int platform)
	{
		switch (platform) {
		case PlatformYouTube:
			return YouTubeTitleMax;
		case PlatformTwitch:
			return 140;
		default:
			return 0;
		}
	}

	static bool Covered(int p) { return StreamerBot::Instance()->Covers(p); }

	bool Ticked(int p) const { return Covered(p) && ticks[p]->isChecked(); }

	/* Twitch or Kick are there, so there is a title above to take over */
	static bool TopCovered() { return Covered(PlatformTwitch) || Covered(PlatformKick); }

	/* YouTube takes the title of the upper part */
	bool SameTitle() const { return Covered(PlatformYouTube) && TopCovered() && sameTitle->isChecked(); }

	QString YouTubeTitle() const { return (SameTitle() ? title->text() : youtubeTitle->text()).trimmed(); }

	QString TitleFor(int p) const
	{
		const QString own = ownTitles[p]->text().trimmed();
		return own.isEmpty() ? title->text().trimmed() : own;
	}

	/* Chosen for the current YouTube stream (empty: unchanged) */
	QString Privacy() const
	{
		return StreamerBot::Instance()->CanEditYouTube() ? youtubePrivacy->currentData().toString() : QString();
	}

	QString Description() const
	{
		return StreamerBot::Instance()->CanEditYouTube() ? description->toPlainText().trimmed() : QString();
	}

	static StreamInfoEntry Entry(int platform)
	{
		for (const StreamInfoEntry &e : ChatHub::Instance()->Info())
			if (e.platform == platform)
				return e;
		return StreamInfoEntry();
	}

	/* Action there, but older than the one in this DragonCast */
	static bool Outdated()
	{
		StreamerBot *bot = StreamerBot::Instance();
		return bot->Action() == StreamerBot::ActionInstalled && bot->ActionVersion() > 0 &&
		       bot->ActionVersion() < StreamerBot::LatestActionVersion();
	}

	void UpdateState()
	{
		/* Also called for news from Streamer.bot: SaveFields writes changes only */
		if (!storeFile.isEmpty() && !saveTimer.isActive())
			saveTimer.start();
		StreamerBot *bot = StreamerBot::Instance();
		const bool installed = bot->Action() == StreamerBot::ActionInstalled;
		const bool outdated = Outdated();
		const bool busy = !requestId.isEmpty();
		const bool usable = bot->Ready() && installed && !busy;
		const QString why = !bot->Ready() ? T("Info.NotConnected")
				    : !installed  ? T("Info.ActionMissingShort")
						  : QString();
		missing->setVisible(bot->Ready() && (bot->Action() == StreamerBot::ActionMissing || outdated));
		missingText->setText(outdated ? T("Info.ActionOutdated") : T("Info.ActionMissing"));
		if (installed && !outdated)
			copied->hide();
		noPlatform->setVisible(bot->Ready() && !TopCovered() && !Covered(PlatformYouTube));
		presetBar->setEnabled(usable);
		presetDelete->setEnabled(presetBox->currentIndex() > 0);

		UpdateTop(usable);
		UpdateYouTube(usable);
		for (QPushButton *button : {apply, youtubeApply})
			button->setToolTip(why);
		apply->setText(busy && !youtubeRequest ? T("Info.Sending") : T("Info.Apply"));
		youtubeApply->setText(busy && youtubeRequest ? T("Info.Sending") : T("Info.ApplyYouTube"));
	}

	/* Twitch and Kick */
	void UpdateTop(bool usable)
	{
		const bool shown = TopCovered() || !Covered(PlatformYouTube);
		toggle->setVisible(shown);
		body->setVisible(shown && toggle->isChecked());
		platformBox->setVisible(TopCovered());
		category->setPlaceholderText(StreamerBot::Instance()->CanSearch() ? T("Info.CategorySearchHint")
										  : T("Info.CategoryHint"));
		const QString name = category->text().trimmed();
		const bool isFavourite = !name.isEmpty() && IndexOf(store.favourites, name) >= 0;
		favourite->setEnabled(!name.isEmpty());
		favourite->setText(isFavourite ? QStringLiteral("★") : QStringLiteral("☆"));
		favourite->setToolTip(isFavourite ? T("Info.Unfavourite") : T("Info.Favourite"));

		/* Counter: the tightest limit among the platforms that use this title */
		int limit = SameTitle() ? YouTubeTitleMax : 0;
		bool somethingToDo = false, somethingToTake = false;
		for (int p : TopPlatforms) {
			ticks[p]->setVisible(Covered(p));
			ownTitles[p]->setVisible(Covered(p));
			ownTitles[p]->setEnabled(Ticked(p));
			const StreamInfoEntry e = Entry(p);
			somethingToTake = somethingToTake || !e.title.isEmpty() || !e.categoryName.isEmpty();
			if (!Ticked(p))
				continue;
			if (ownTitles[p]->text().trimmed().isEmpty() && Limit(p) > 0)
				limit = limit == 0 ? Limit(p) : std::min(limit, Limit(p));
			somethingToDo = somethingToDo || !TitleFor(p).isEmpty() || !name.isEmpty();
		}
		const qsizetype length = title->text().trimmed().size();
		ShowCount(counter, length, limit);
		form->setEnabled(usable);
		platformBox->setEnabled(usable);
		takeCurrent->setEnabled(usable && somethingToTake);
		apply->setEnabled(usable && somethingToDo && (limit == 0 || length <= limit));
	}

	void UpdateYouTube(bool usable)
	{
		youtubePart->setVisible(Covered(PlatformYouTube));
		const bool same = SameTitle();
		sameTitle->setVisible(TopCovered());
		youtubeTitle->setEnabled(!same);
		{
			/* Longer ones are shown in full and counted, not cut */
			const QSignalBlocker block(youtubeTitle);
			youtubeTitle->setMaxLength(same ? 32767 : YouTubeTitleMax);
			if (same && youtubeTitle->text() != title->text())
				youtubeTitle->setText(title->text());
			mirrored = mirrored || same;
		}
		const QString wantedTitle = YouTubeTitle(), text = description->toPlainText().trimmed();
		ShowCount(youtubeCounter, wantedTitle.size(), YouTubeTitleMax);
		ShowCount(descriptionCounter, text.size(), YouTubeDescriptionMax);
		static const QRegularExpression refused(QStringLiteral("[<>]"));
		characterNote->setVisible(wantedTitle.contains(refused) || text.contains(refused));

		const bool details = StreamerBot::Instance()->CanEditYouTube();
		const QString old = details ? QString() : T("Info.PrivacyOutdated");
		description->setEnabled(details);
		description->setToolTip(old);
		youtubePrivacy->setEnabled(details);
		youtubePrivacy->setToolTip(details ? T("Info.PrivacyTip") : old);
		autoPrivacy->setEnabled(details);
		autoPrivacy->setToolTip(details ? T("Info.AutoPrivacyTip") : old);
		autoPrivacyNote->setVisible(!store.autoPrivacy.isEmpty());

		const StreamInfoEntry e = Entry(PlatformYouTube);
		youtubeForm->setEnabled(usable);
		youtubeTakeCurrent->setEnabled(usable && (!e.title.isEmpty() || !e.categoryName.isEmpty()));
		youtubeApply->setEnabled(usable && wantedTitle.size() <= YouTubeTitleMax &&
					 text.size() <= YouTubeDescriptionMax &&
					 (!wantedTitle.isEmpty() || !Description().isEmpty() || !Privacy().isEmpty() ||
					  !youtubeCategory->currentData().toString().isEmpty()));
	}

	void CopyImport()
	{
		char *path = obs_module_file("streamerbot/DragonCast-StreamInfo.txt");
		QFile file(path ? QString::fromUtf8(path) : QString());
		bfree(path);
		if (!file.open(QIODevice::ReadOnly)) {
			copied->setText(T("Info.ImportMissing"));
			copied->show();
			return;
		}
		QGuiApplication::clipboard()->setText(QString::fromLatin1(file.readAll()).trimmed());
		copied->setText(T("Info.Copied"));
		copied->show();
	}

	/* ---- Category suggestions ---- */

	/* What is known about a category name: from a search, a favourite or a recent one */
	CategoryEntry Known(const QString &name) const
	{
		const QString key = name.trimmed().toLower();
		if (key.isEmpty())
			return {};
		if (found.contains(key))
			return found.value(key);
		for (const QList<CategoryEntry> *list : {&store.favourites, &store.recent}) {
			const int i = IndexOf(*list, name);
			if (i >= 0)
				return list->at(i);
		}
		return {name.trimmed(), QString(), QString()};
	}

	QIcon IconFor(const QString &url)
	{
		if (url.isEmpty())
			return QIcon();
		const QPixmap pixmap = BoxArts().value(url);
		if (!pixmap.isNull())
			return QIcon(pixmap);
		if (!BoxArts().contains(url) && !loading.contains(url)) {
			loading.insert(url);
			HttpRequest request;
			request.url = url;
			Http::Async(request, this, [this, url](const HttpResponse &response) {
				loading.remove(url);
				QPixmap image;
				if (response.Ok())
					image.loadFromData(response.body);
				/* A broken one stays empty and is not asked for again */
				BoxArts().insert(url, image);
				if (image.isNull())
					return;
				for (int row = 0; row < suggestions->rowCount(); row++) {
					QStandardItem *item = suggestions->item(row);
					if (item->data(Qt::UserRole + 1).toString() == url)
						item->setIcon(QIcon(image));
				}
			});
		}
		return QIcon();
	}

	/* Fills the list under the category field: favourites, recent ones, then Twitch's hits */
	void Suggest()
	{
		const QString text = category->text().trimmed();
		const QString key = text.toLower();
		suggestions->clear();
		QSet<QString> added;
		auto add = [&](const CategoryEntry &e, bool bold) {
			const QString lower = e.name.toLower();
			if (e.name.isEmpty() || added.contains(lower) || suggestions->rowCount() >= SuggestionMax)
				return;
			added.insert(lower);
			auto *item = new QStandardItem(e.name);
			item->setData(e.id, Qt::UserRole);
			item->setData(e.boxArt, Qt::UserRole + 1);
			item->setIcon(IconFor(e.boxArt));
			if (bold) {
				QFont font = item->font();
				font.setBold(true);
				item->setFont(font);
			}
			suggestions->appendRow(item);
		};
		for (const CategoryEntry &e : store.favourites)
			if (key.isEmpty() || e.name.toLower().contains(key))
				add(e, true);
		for (const CategoryEntry &e : store.recent)
			if (key.isEmpty() || e.name.toLower().contains(key))
				add(e, false);
		/* Twitch's hits for this text, or the last ones while the next search runs */
		const QList<CategoryEntry> hits = results.contains(key) ? results.value(key) : lastHits;
		for (const CategoryEntry &e : hits)
			add(e, false);
		/* Only the text itself: nothing to choose */
		if (suggestions->rowCount() == 1 &&
		    suggestions->item(0)->text().compare(text, Qt::CaseInsensitive) == 0)
			suggestions->clear();
		if (category->hasFocus() && suggestions->rowCount() > 0)
			completer->complete();
		else if (suggestions->rowCount() == 0)
			completer->popup()->hide();
	}

	void Search()
	{
		StreamerBot *bot = StreamerBot::Instance();
		const QString text = category->text().trimmed();
		if (text.size() < 2 || !bot->CanSearch() || results.contains(text.toLower()))
			return;
		searchId = bot->SearchCategories(text);
	}

	void OnFound(const QString &query, const QJsonArray &array, const QString &error)
	{
		if (!error.isEmpty()) {
			searchNote->setText(error == QLatin1String("notwitch") ? T("Info.SearchNoTwitch")
									       : T("Info.SearchFailed").arg(error));
			searchNote->show();
			return;
		}
		searchNote->hide();
		QList<CategoryEntry> hits;
		for (const QJsonValue &v : array) {
			const QJsonObject o = v.toObject();
			CategoryEntry e{o.value(QStringLiteral("name")).toString().trimmed(),
					o.value(QStringLiteral("id")).toString(),
					BoxArtUrl(o.value(QStringLiteral("boxArt")).toString())};
			if (e.name.isEmpty())
				continue;
			hits.append(e);
			found.insert(e.name.toLower(), e);
		}
		results.insert(query.trimmed().toLower(), hits);
		lastHits = hits;
		/* Still typing something else: the next search follows */
		if (query.trimmed().compare(category->text().trimmed(), Qt::CaseInsensitive) == 0)
			Suggest();
		else
			searchTimer.start();
	}

	void ToggleFavourite()
	{
		const QString name = category->text().trimmed();
		if (name.isEmpty())
			return;
		const int i = IndexOf(store.favourites, name);
		if (i >= 0)
			store.favourites.removeAt(i);
		else
			store.favourites.append(Known(name));
		store.Save();
		UpdateState();
	}

	void FillListMenu()
	{
		listMenu->clear();
		auto addEntries = [this](const QString &heading, const QList<CategoryEntry> &list) {
			if (list.isEmpty())
				return;
			listMenu->addSection(heading);
			for (const CategoryEntry &e : list) {
				QAction *a = listMenu->addAction(IconFor(e.boxArt), e.name);
				const QString name = e.name;
				connect(a, &QAction::triggered, this, [this, name]() {
					category->setText(name);
					UpdateState();
				});
			}
		};
		addEntries(T("Info.Favourites"), store.favourites);
		addEntries(T("Info.Recent"), store.recent);
		if (store.favourites.isEmpty() && store.recent.isEmpty()) {
			listMenu->addAction(T("Info.NoSaved"))->setEnabled(false);
			return;
		}
		if (!store.recent.isEmpty()) {
			listMenu->addSeparator();
			connect(listMenu->addAction(T("Info.ClearRecent")), &QAction::triggered, this, [this]() {
				store.recent.clear();
				store.Save();
			});
		}
	}

	/* A category that was set goes to the top of the recent ones */
	void Remember(const QJsonObject &results)
	{
		const QString name = sentCategory.name.trimmed();
		if (name.isEmpty())
			return;
		bool ok = false;
		QString setName = name;
		for (int p : {PlatformTwitch, PlatformKick}) {
			const QJsonObject r = results.value(QString::fromLatin1(PlatformKeys[p])).toObject();
			if (r.value(QStringLiteral("category")).toString() != QLatin1String("ok"))
				continue;
			ok = true;
			/* Twitch's spelling, when it found the category by name */
			const QString reported = r.value(QStringLiteral("name")).toString().trimmed();
			if (p == PlatformTwitch && !reported.isEmpty())
				setName = reported;
		}
		if (!ok)
			return;
		CategoryEntry e = setName.compare(name, Qt::CaseInsensitive) == 0 ? sentCategory : Known(setName);
		e.name = setName;
		const int i = IndexOf(store.recent, setName);
		if (i >= 0)
			store.recent.removeAt(i);
		store.recent.prepend(e);
		while (store.recent.size() > RecentMax)
			store.recent.removeLast();
		store.Save();
	}

	/* ---- Visibility of new YouTube streams ---- */

	void Handled(const QString &broadcast)
	{
		if (broadcast.isEmpty() || store.autoHandled.contains(broadcast))
			return;
		store.autoHandled.append(broadcast);
		while (store.autoHandled.size() > HandledMax)
			store.autoHandled.removeFirst();
		store.Save();
	}

	static QString CurrentBroadcast() { return StreamerBot::Instance()->OpenBroadcast(); }

	/* Counts from the next new stream on: choosing it must not publish the one waiting now */
	void SetAutoPrivacy()
	{
		store.autoPrivacy = autoPrivacy->currentData().toString();
		Handled(CurrentBroadcast());
		store.Save();
		UpdateState();
	}

	void OnBroadcast(const QString &broadcast, const QString &privacy, const QString &status)
	{
		StreamerBot *bot = StreamerBot::Instance();
		if (store.waitingBroadcast != bot->WaitingBroadcast()) {
			store.waitingBroadcast = bot->WaitingBroadcast();
			store.Save();
		}
		if (store.autoPrivacy.isEmpty() || privacy.isEmpty() || status == QLatin1String("complete") ||
		    store.autoHandled.contains(broadcast) || !bot->CanEditYouTube())
			return;
		if (privacy == store.autoPrivacy) {
			Handled(broadcast);
			return;
		}
		for (const AutoRequest &r : autoRequests)
			if (r.broadcast == broadcast)
				return;
		if (++autoTries[broadcast] > AutoPrivacyTries)
			return;
		StreamerBot::InfoChange change;
		change.platforms[PlatformYouTube] = true;
		change.youtubePrivacy = store.autoPrivacy;
		change.youtubeId = broadcast;
		const QString id = bot->ChangeInfo(change);
		if (!id.isEmpty())
			autoRequests.insert(id, {broadcast, store.autoPrivacy});
	}

	void OnAutoPrivacy(const AutoRequest &request, const QJsonObject &results)
	{
		const QJsonObject r = results.value(QString::fromLatin1(PlatformKeys[PlatformYouTube])).toObject();
		const QString status = r.value(QStringLiteral("privacy")).toString();
		const bool ok = status == QLatin1String("ok");
		if (ok)
			Handled(request.broadcast);
		obs_log(ok ? LOG_INFO : LOG_WARNING, "new YouTube stream: visibility \"%s\" %s",
			request.privacy.toUtf8().constData(), ok ? "set" : "could not be set");
		QString line = QStringLiteral("<b style=\"color:%1\">%2</b>: %3 %4")
				       .arg(AccountManager::Color(PlatformYouTube).lighter(130).name(),
					    Esc(AccountManager::Name(PlatformYouTube)),
					    Esc(T("Info.AutoPrivacyDone").arg(PrivacyName(request.privacy))),
					    Status(status));
		const QString error = r.value(QStringLiteral("error")).toString();
		if (!error.isEmpty())
			line += QStringLiteral(" <span style=\"color:#aaa\">(%1)</span>").arg(Esc(error));
		youtubeResult->setText(line);
	}

	/* Chosen by hand: the automatic one leaves this stream alone from now on, and the
	 * choice is used up, so changing a title later does not hide the next stream */
	void RememberPrivacy(const QJsonObject &results)
	{
		const QJsonObject r = results.value(QString::fromLatin1(PlatformKeys[PlatformYouTube])).toObject();
		if (r.value(QStringLiteral("privacy")).toString() != QLatin1String("ok"))
			return;
		youtubePrivacy->setCurrentIndex(0);
		if (!store.autoPrivacy.isEmpty())
			Handled(CurrentBroadcast());
	}

	/* ---- Presets ---- */

	void LoadStore()
	{
		/* Still what was typed for the profile before */
		SaveFields();
		storeFile = InfoStore::File();
		store.Load();
		StreamerBot::Instance()->SetWaitingBroadcast(store.waitingBroadcast);
		autoRequests.clear();
		autoTries.clear();
		autoPrivacy->setCurrentIndex(std::max(0, autoPrivacy->findData(store.autoPrivacy)));
		const InfoPreset fields = InfoPreset::From(store.fields);
		FillPresets(fields.name);
		Fill(fields);
		toggle->setChecked(store.fields.value(QStringLiteral("open")).toBool(true));
		youtubeToggle->setChecked(store.fields.value(QStringLiteral("youtubeOpen")).toBool(true));
		UpdateState();
	}

	/* The fields as they are, in the same form as a preset */
	InfoPreset Current() const
	{
		InfoPreset p;
		p.title = title->text();
		p.category = Known(category->text());
		p.youtubeCategory = youtubeCategory->currentData().toString();
		p.youtubePrivacy = youtubePrivacy->currentData().toString();
		for (int i : TopPlatforms) {
			p.ownTitles[i] = ownTitles[i]->text();
			p.platforms[i] = ticks[i]->isChecked();
		}
		p.youtubeDescription = description->toPlainText();
		p.youtubeSameTitle = sameTitle->isChecked();
		p.ownTitles[PlatformYouTube] = mirrored ? keptTitle : youtubeTitle->text();
		return p;
	}

	void Fill(const InfoPreset &p)
	{
		title->setText(p.title);
		category->setText(p.category.name);
		if (!p.category.id.isEmpty())
			found.insert(p.category.name.toLower(), p.category);
		youtubeCategory->setCurrentIndex(std::max(0, youtubeCategory->findData(p.youtubeCategory)));
		youtubePrivacy->setCurrentIndex(std::max(0, youtubePrivacy->findData(p.youtubePrivacy)));
		for (int i : TopPlatforms) {
			ownTitles[i]->setText(p.ownTitles[i]);
			ticks[i]->setChecked(p.platforms[i]);
		}
		description->setPlainText(p.youtubeDescription);
		SetYouTubeTitle(p.youtubeSameTitle, p.ownTitles[PlatformYouTube]);
		result->clear();
		youtubeResult->clear();
	}

	void SaveFields()
	{
		saveTimer.stop();
		/* Renamed or deleted profile: its folder is gone */
		if (storeFile.isEmpty() || !QFileInfo(storeFile).dir().exists())
			return;
		InfoPreset p = Current();
		p.name = presetBox->currentIndex() > 0 ? presetBox->currentText() : QString();
		QJsonObject fields = p.Json();
		fields.insert(QStringLiteral("open"), toggle->isChecked());
		fields.insert(QStringLiteral("youtubeOpen"), youtubeToggle->isChecked());
		if (fields == store.fields)
			return;
		store.fields = fields;
		store.Save(storeFile);
	}

	void FillPresets(const QString &select)
	{
		presetBox->clear();
		presetBox->addItem(T("Info.PresetChoose"));
		for (const InfoPreset &p : store.presets)
			presetBox->addItem(p.name);
		const int index = select.isEmpty() ? 0 : presetBox->findText(select);
		presetBox->setCurrentIndex(std::max(0, index));
	}

	void UsePreset(int index)
	{
		UpdateState();
		if (index <= 0 || index > store.presets.size())
			return;
		Fill(store.presets[index - 1]);
		UpdateState();
	}

	void SavePreset()
	{
		const QString current = presetBox->currentIndex() > 0 ? presetBox->currentText() : QString();
		bool ok = false;
		const QString name = QInputDialog::getText(this, T("Info.PresetSaveTitle"), T("Info.PresetName"),
							   QLineEdit::Normal, current, &ok)
					     .trimmed();
		if (!ok || name.isEmpty())
			return;
		int existing = -1;
		for (int i = 0; i < store.presets.size(); i++)
			if (store.presets[i].name == name)
				existing = i;
		if (existing >= 0 && name != current &&
		    QMessageBox::question(this, T("Info.PresetSaveTitle"), T("Info.PresetOverwrite").arg(name)) !=
			    QMessageBox::Yes)
			return;
		InfoPreset p = Current();
		p.name = name;
		if (existing >= 0)
			store.presets[existing] = p;
		else
			store.presets.append(p);
		store.Save();
		FillPresets(name);
		UpdateState();
	}

	void DeletePreset()
	{
		const int index = presetBox->currentIndex();
		if (index <= 0 || index > store.presets.size())
			return;
		const QString name = store.presets[index - 1].name;
		if (QMessageBox::question(this, T("Info.PresetDelete"), T("Info.PresetDeleteAsk").arg(name)) !=
		    QMessageBox::Yes)
			return;
		store.presets.removeAt(index - 1);
		store.Save();
		FillPresets(QString());
		UpdateState();
	}

	void SetYouTubeTitle(bool same, const QString &text)
	{
		sameTitle->setChecked(same);
		keptTitle = text;
		/* Without Twitch and Kick there is nothing to take over: then the field counts */
		mirrored = same && text.isEmpty();
		youtubeTitle->setText(mirrored ? title->text() : text);
		UpdateState();
	}

	/* ---- Current values, sending, results ---- */

	/* Fills the fields with what Twitch and Kick show now */
	void TakeCurrent()
	{
		QString mainTitle, mainCategory;
		for (int p : TopPlatforms) {
			const StreamInfoEntry e = Entry(p);
			if (mainTitle.isEmpty())
				mainTitle = e.title;
			if (mainCategory.isEmpty())
				mainCategory = e.categoryName;
		}
		title->setText(mainTitle);
		category->setText(mainCategory);
		for (int p : TopPlatforms) {
			const StreamInfoEntry e = Entry(p);
			ownTitles[p]->setText(e.title == mainTitle ? QString() : e.title);
		}
		result->clear();
	}

	/* The same for YouTube. Not the visibility: taken over as "private", the next
	 * change of the title would hide a stream made public since */
	void TakeCurrentYouTube()
	{
		const StreamInfoEntry e = Entry(PlatformYouTube);
		const bool same = TopCovered() && !e.title.isEmpty() && e.title == title->text().trimmed();
		SetYouTubeTitle(same, same ? QString() : e.title);
		description->setPlainText(e.description);
		youtubeCategory->setCurrentIndex(std::max(0, youtubeCategory->findData(e.categoryName)));
		youtubeResult->clear();
	}

	void Send(const StreamerBot::InfoChange &change, bool youtubeOnly)
	{
		youtubeRequest = youtubeOnly;
		requestId = StreamerBot::Instance()->ChangeInfo(change);
		(youtubeOnly ? youtubeResult : result)
			->setText(requestId.isEmpty() ? QStringLiteral("<span style=\"color:#ff6060\">%1</span>")
								.arg(Esc(T("Info.NotConnected")))
						      : QString());
		UpdateState();
	}

	/* Twitch and Kick, and YouTube's title when it is the same */
	void Apply()
	{
		if (!apply->isEnabled())
			return;
		StreamerBot::InfoChange change;
		change.title = title->text();
		change.category = category->text();
		for (int p : TopPlatforms) {
			change.platforms[p] = Ticked(p);
			change.ownTitle[p] = ownTitles[p]->text();
		}
		change.platforms[PlatformYouTube] = SameTitle() && !change.title.trimmed().isEmpty();
		/* Picked from Twitch's list: set by id, so the right one is found for sure */
		sentCategory = Known(change.category);
		if (Ticked(PlatformTwitch))
			change.twitchCategoryId = sentCategory.id;
		Send(change, false);
	}

	void ApplyYouTube()
	{
		if (!youtubeApply->isEnabled())
			return;
		StreamerBot::InfoChange change;
		change.platforms[PlatformYouTube] = true;
		change.title = YouTubeTitle();
		change.youtubeCategory = youtubeCategory->currentData().toString();
		change.youtubeDescription = Description();
		change.youtubePrivacy = Privacy();
		sentCategory = CategoryEntry();
		Send(change, true);
	}

	static QString Status(const QString &status)
	{
		if (status == QLatin1String("ok"))
			return QStringLiteral("<span style=\"color:#7ccf7c\">✓</span>");
		const char *key = status == QLatin1String("notfound")      ? "Info.StatusNotFound"
				  : status == QLatin1String("nobroadcast") ? "Info.StatusNoBroadcast"
									   : "Info.StatusFailed";
		return QStringLiteral("<span style=\"color:#ff6060\">%1</span>").arg(Esc(T(key)));
	}

	void ShowResults(const QJsonObject &results, QLabel *where)
	{
		static const int order[PlatformCount] = {PlatformTwitch, PlatformKick, PlatformYouTube};
		QStringList lines;
		for (int p : order) {
			const QJsonObject r = results.value(QString::fromLatin1(PlatformKeys[p])).toObject();
			if (r.isEmpty())
				continue;
			QStringList parts;
			const QString titleStatus = r.value(QStringLiteral("title")).toString();
			const QString categoryStatus = r.value(QStringLiteral("category")).toString();
			if (titleStatus != QLatin1String("skipped"))
				parts << T("Info.ResultTitle").arg(Status(titleStatus));
			if (categoryStatus != QLatin1String("skipped")) {
				QString c = T("Info.ResultCategory").arg(Status(categoryStatus));
				const QString name = r.value(QStringLiteral("name")).toString();
				if (categoryStatus == QLatin1String("ok") && !name.isEmpty())
					c += QStringLiteral(" (%1)").arg(Esc(name));
				parts << c;
			}
			/* Not reported at all by an action older than version 3 */
			const QString skipped = QStringLiteral("skipped");
			const QString descriptionStatus = r.value(QStringLiteral("description")).toString(skipped);
			const QString privacyStatus = r.value(QStringLiteral("privacy")).toString(skipped);
			if (descriptionStatus != skipped)
				parts << T("Info.ResultDescription").arg(Status(descriptionStatus));
			if (privacyStatus != skipped)
				parts << T("Info.ResultPrivacy").arg(Status(privacyStatus));
			QString line = QStringLiteral("<b style=\"color:%1\">%2</b>: %3")
					       .arg(AccountManager::Color(p).lighter(130).name(),
						    Esc(AccountManager::Name(p)), parts.join(QStringLiteral(" · ")));
			const QString error = r.value(QStringLiteral("error")).toString();
			if (parts.isEmpty() && error.isEmpty())
				continue;
			if (!error.isEmpty())
				line += QStringLiteral(" <span style=\"color:#aaa\">(%1)</span>").arg(Esc(error));
			lines << line;
		}
		if (results.value(QString::fromLatin1(PlatformKeys[PlatformYouTube]))
			    .toObject()
			    .toVariantMap()
			    .values()
			    .contains(QStringLiteral("nobroadcast")))
			lines << QStringLiteral("<span style=\"color:#aaa\">%1</span>")
					 .arg(Esc(T("Info.NoBroadcastHint")));
		where->setText(lines.isEmpty() ? Esc(T("Info.NoPlatform")) : lines.join(QStringLiteral("<br>")));
	}

	QVBoxLayout *top;
	QToolButton *toggle;
	QWidget *body;
	QWidget *missing;
	QLabel *missingText;
	QLabel *copied;
	QWidget *form;
	QWidget *presetBar;
	QComboBox *presetBox;
	QPushButton *presetSave;
	QPushButton *presetDelete;
	QLineEdit *title;
	QLabel *counter;
	QLineEdit *category;
	QStandardItemModel *suggestions;
	QCompleter *completer;
	QToolButton *favourite;
	QToolButton *listButton;
	QMenu *listMenu;
	QLabel *searchNote;
	QWidget *platformBox;
	/* Only those of TopPlatforms */
	QCheckBox *ticks[PlatformCount] = {};
	QLineEdit *ownTitles[PlatformCount] = {};
	QLabel *noPlatform;
	QPushButton *takeCurrent;
	QPushButton *apply;
	QLabel *result;

	QWidget *youtubePart;
	QToolButton *youtubeToggle;
	QWidget *youtubeForm;
	QLineEdit *youtubeTitle;
	QLabel *youtubeCounter;
	QCheckBox *sameTitle;
	/* YouTube's own title while the field shows a copy of the common one */
	QString keptTitle;
	bool mirrored = false;
	QPlainTextEdit *description;
	QLabel *descriptionCounter;
	QLabel *characterNote;
	QComboBox *youtubePrivacy;
	QComboBox *autoPrivacy;
	QLabel *autoPrivacyNote;
	QComboBox *youtubeCategory;
	QPushButton *youtubeTakeCurrent;
	QPushButton *youtubeApply;
	QLabel *youtubeResult;

	InfoStore store;
	QString storeFile;
	QTimer saveTimer;
	/* The change waiting for Streamer.bot's answer, and its category */
	QString requestId;
	CategoryEntry sentCategory;
	/* Sent from the YouTube part: its answer belongs there */
	bool youtubeRequest = false;
	/* New YouTube streams being changed, by request id, and tries per stream */
	QHash<QString, AutoRequest> autoRequests;
	QHash<QString, int> autoTries;
	/* Twitch search: hits per search text, every hit by its name */
	QTimer searchTimer;
	QString searchId;
	QHash<QString, QList<CategoryEntry>> results;
	QList<CategoryEntry> lastHits;
	QHash<QString, CategoryEntry> found;
	QSet<QString> loading;
};

QWidget *CreateStreamInfoEditor(QWidget *parent, QWidget *youtubeState)
{
	return new StreamInfoEditor(parent, youtubeState);
}
