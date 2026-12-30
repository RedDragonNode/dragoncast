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
#include <QPushButton>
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
/* New YouTube streams: remembered ones, and tries per stream */
static const int HandledMax = 30;
static const int AutoPrivacyTries = 3;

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
	QString ownTitles[PlatformCount];
	bool platforms[PlatformCount] = {true, true, true};
};

struct InfoStore {
	QList<CategoryEntry> favourites;
	QList<CategoryEntry> recent;
	QList<InfoPreset> presets;
	/* Visibility every new YouTube stream gets once (empty: left alone), and
	 * the streams that are done, so a later change by hand stays */
	QString autoPrivacy;
	QStringList autoHandled;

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
		for (const QJsonValue &v : root.value(QStringLiteral("presets")).toArray()) {
			const QJsonObject o = v.toObject();
			InfoPreset p;
			p.name = o.value(QStringLiteral("name")).toString().trimmed();
			if (p.name.isEmpty())
				continue;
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
			presets.append(p);
		}
	}

	void Save() const
	{
		const QString path = File();
		if (path.isEmpty())
			return;
		QJsonArray presetArray;
		for (const InfoPreset &p : presets) {
			QJsonObject own, on;
			for (int i = 0; i < PlatformCount; i++) {
				const QString key = QString::fromLatin1(PlatformKeys[i]);
				if (!p.ownTitles[i].trimmed().isEmpty())
					own.insert(key, p.ownTitles[i]);
				on.insert(key, p.platforms[i]);
			}
			presetArray.append(QJsonObject{{QStringLiteral("name"), p.name},
						       {QStringLiteral("title"), p.title},
						       {QStringLiteral("category"), p.category.Json()},
						       {QStringLiteral("youtubeCategory"), p.youtubeCategory},
						       {QStringLiteral("youtubePrivacy"), p.youtubePrivacy},
						       {QStringLiteral("ownTitles"), own},
						       {QStringLiteral("platforms"), on}});
		}
		const QJsonObject root{
			{QStringLiteral("favourites"), Array(favourites)},
			{QStringLiteral("recent"), Array(recent)},
			{QStringLiteral("presets"), presetArray},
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
	explicit StreamInfoEditor(QWidget *parent) : QFrame(parent)
	{
		setFrameShape(QFrame::NoFrame);
		auto *outer = new QVBoxLayout(this);
		outer->setContentsMargins(0, 6, 0, 0);
		outer->setSpacing(4);

		toggle = new QToolButton(this);
		toggle->setText(T("Info.Edit"));
		toggle->setCheckable(true);
		toggle->setChecked(true);
		toggle->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
		toggle->setArrowType(Qt::DownArrow);
		toggle->setAutoRaise(true);
		toggle->setStyleSheet(QStringLiteral("QToolButton { font-weight: bold; border: none; }"));
		outer->addWidget(toggle);

		body = new QWidget(this);
		auto *layout = new QVBoxLayout(body);
		layout->setContentsMargins(0, 0, 0, 0);
		layout->setSpacing(6);
		outer->addWidget(body);

		/* The action is not in Streamer.bot yet, or an older version is */
		missing = new QWidget(body);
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
		layout->addWidget(missing);

		form = new QWidget(body);
		auto *formLayout = new QFormLayout(form);
		formLayout->setContentsMargins(0, 0, 0, 0);

		/* Presets: everything below under one name */
		auto *presetRow = new QHBoxLayout();
		presetBox = new QComboBox(form);
		presetBox->setToolTip(T("Info.PresetTip"));
		presetSave = new QPushButton(T("Info.PresetSave"), form);
		presetSave->setToolTip(T("Info.PresetTip"));
		presetDelete = new QPushButton(T("Info.PresetDelete"), form);
		presetRow->addWidget(presetBox, 1);
		presetRow->addWidget(presetSave);
		presetRow->addWidget(presetDelete);
		formLayout->addRow(T("Info.Preset"), presetRow);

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

		youtubeCategory = new QComboBox(form);
		youtubeCategory->addItem(T("Info.Unchanged"), QString());
		/* Names as YouTube's API knows them (Streamer.bot sets the category by name) */
		for (const char *name :
		     {"Gaming", "Entertainment", "People & Blogs", "Music", "Education", "Science & Technology",
		      "Howto & Style", "Comedy", "Sports", "Film & Animation", "Autos & Vehicles", "Pets & Animals",
		      "Travel & Events", "News & Politics", "Nonprofits & Activism"})
			youtubeCategory->addItem(QString::fromUtf8(name), QString::fromUtf8(name));
		youtubeLabel = new QLabel(T("Info.YouTubeCategory"), form);
		formLayout->addRow(youtubeLabel, youtubeCategory);

		/* Visibility of the current stream, and of every new one */
		youtubePrivacy = new SteadyComboBox(form);
		youtubePrivacy->addItem(T("Info.Unchanged"), QString());
		autoPrivacy = new SteadyComboBox(form);
		autoPrivacy->addItem(T("Info.AutoPrivacyOff"), QString());
		for (const char *privacy : Privacies) {
			const QString value = QString::fromLatin1(privacy);
			youtubePrivacy->addItem(PrivacyName(value), value);
			autoPrivacy->addItem(T("Info.AutoPrivacyAlways").arg(PrivacyName(value)), value);
		}
		privacyLabel = new QLabel(T("Info.Privacy"), form);
		autoPrivacyLabel = new QLabel(T("Info.AutoPrivacy"), form);
		autoPrivacyNote = new QLabel(T("Info.AutoPrivacyNote"), form);
		autoPrivacyNote->setWordWrap(true);
		autoPrivacyNote->setStyleSheet(QStringLiteral("color: #aaa;"));
		formLayout->addRow(privacyLabel, youtubePrivacy);
		formLayout->addRow(autoPrivacyLabel, autoPrivacy);
		formLayout->addRow(QString(), autoPrivacyNote);
		layout->addWidget(form);

		/* One row per platform: tick and an optional title of its own */
		platformBox = new QWidget(body);
		auto *grid = new QGridLayout(platformBox);
		grid->setContentsMargins(0, 0, 0, 0);
		grid->setHorizontalSpacing(8);
		static const int order[PlatformCount] = {PlatformTwitch, PlatformKick, PlatformYouTube};
		for (int i = 0; i < PlatformCount; i++) {
			const int p = order[i];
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
			grid->addWidget(ticks[p], i, 0);
			grid->addWidget(ownTitles[p], i, 1);
			connect(ticks[p], &QCheckBox::toggled, this, [this]() { UpdateState(); });
			connect(ownTitles[p], &QLineEdit::textChanged, this, [this]() { UpdateState(); });
		}
		ticks[PlatformYouTube]->setToolTip(T("Info.YouTubeNote"));
		ownTitles[PlatformYouTube]->setToolTip(T("Info.YouTubeNote"));
		grid->setColumnStretch(1, 1);
		layout->addWidget(platformBox);
		noPlatform = new QLabel(T("Info.NoPlatform"), body);
		noPlatform->setWordWrap(true);
		layout->addWidget(noPlatform);

		auto *buttons = new QHBoxLayout();
		takeCurrent = new QPushButton(T("Info.TakeCurrent"), body);
		apply = new QPushButton(T("Info.Apply"), body);
		apply->setDefault(true);
		buttons->addWidget(takeCurrent);
		buttons->addStretch(1);
		buttons->addWidget(apply);
		layout->addLayout(buttons);

		result = new QLabel(body);
		result->setWordWrap(true);
		result->setTextFormat(Qt::RichText);
		result->setTextInteractionFlags(Qt::TextSelectableByMouse);
		layout->addWidget(result);

		connect(toggle, &QToolButton::toggled, this, [this](bool on) {
			body->setVisible(on);
			toggle->setArrowType(on ? Qt::DownArrow : Qt::RightArrow);
		});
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
		connect(youtubeCategory, &QComboBox::currentIndexChanged, this, [this]() { UpdateState(); });
		connect(youtubePrivacy, &QComboBox::currentIndexChanged, this, [this]() { UpdateState(); });
		connect(autoPrivacy, &QComboBox::activated, this, [this]() { SetAutoPrivacy(); });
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
				ShowResults(results);
				Remember(results);
				RememberPrivacy(results);
				UpdateState();
			});
		connect(bot, &StreamerBot::InfoChangeFailed, this, [this](const QString &id, const QString &error) {
			autoRequests.remove(id);
			if (id != requestId)
				return;
			requestId.clear();
			result->setText(QStringLiteral("<span style=\"color:#ff6060\">%1</span>").arg(Esc(error)));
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

		LoadStore();
		UpdateState();
	}

private:
	/* Longest title a platform takes (0: no limit known) */
	static int Limit(int platform)
	{
		switch (platform) {
		case PlatformYouTube:
			return 100;
		case PlatformTwitch:
			return 140;
		default:
			return 0;
		}
	}

	bool Covered(int p) const { return StreamerBot::Instance()->Covers(p); }

	bool Ticked(int p) const { return Covered(p) && ticks[p]->isChecked(); }

	QString TitleFor(int p) const
	{
		const QString own = ownTitles[p]->text().trimmed();
		return own.isEmpty() ? title->text().trimmed() : own;
	}

	/* Visibility chosen for the current YouTube stream (empty: unchanged) */
	QString Privacy() const
	{
		return StreamerBot::Instance()->CanSetPrivacy() ? youtubePrivacy->currentData().toString() : QString();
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
		StreamerBot *bot = StreamerBot::Instance();
		const bool installed = bot->Action() == StreamerBot::ActionInstalled;
		const bool outdated = Outdated();
		missing->setVisible(bot->Ready() && (bot->Action() == StreamerBot::ActionMissing || outdated));
		missingText->setText(outdated ? T("Info.ActionOutdated") : T("Info.ActionMissing"));
		if (installed && !outdated)
			copied->hide();

		bool anyCovered = false, anyTicked = false;
		for (int p = 0; p < PlatformCount; p++) {
			ticks[p]->setVisible(Covered(p));
			ownTitles[p]->setVisible(Covered(p));
			ownTitles[p]->setEnabled(Ticked(p));
			anyCovered = anyCovered || Covered(p);
			anyTicked = anyTicked || Ticked(p);
		}
		platformBox->setVisible(anyCovered);
		noPlatform->setVisible(bot->Ready() && !anyCovered);
		youtubeLabel->setVisible(Covered(PlatformYouTube));
		youtubeCategory->setVisible(Covered(PlatformYouTube));
		youtubeCategory->setEnabled(Ticked(PlatformYouTube));
		const bool canSetPrivacy = bot->CanSetPrivacy();
		for (QWidget *w : {(QWidget *)privacyLabel, (QWidget *)youtubePrivacy, (QWidget *)autoPrivacyLabel,
				   (QWidget *)autoPrivacy})
			w->setVisible(Covered(PlatformYouTube));
		youtubePrivacy->setEnabled(Ticked(PlatformYouTube) && canSetPrivacy);
		autoPrivacy->setEnabled(canSetPrivacy);
		youtubePrivacy->setToolTip(canSetPrivacy ? T("Info.PrivacyTip") : T("Info.PrivacyOutdated"));
		autoPrivacy->setToolTip(canSetPrivacy ? T("Info.AutoPrivacyTip") : T("Info.PrivacyOutdated"));
		autoPrivacyNote->setVisible(Covered(PlatformYouTube) && !store.autoPrivacy.isEmpty());
		category->setPlaceholderText(bot->CanSearch() ? T("Info.CategorySearchHint") : T("Info.CategoryHint"));

		const QString name = category->text().trimmed();
		const bool isFavourite = !name.isEmpty() && IndexOf(store.favourites, name) >= 0;
		favourite->setEnabled(!name.isEmpty());
		favourite->setText(isFavourite ? QStringLiteral("★") : QStringLiteral("☆"));
		favourite->setToolTip(isFavourite ? T("Info.Unfavourite") : T("Info.Favourite"));
		presetDelete->setEnabled(presetBox->currentIndex() > 0);

		/* Counter: the tightest limit among the platforms that use this title */
		const int length = (int)title->text().trimmed().size();
		int limit = 0;
		for (int p = 0; p < PlatformCount; p++)
			if (Ticked(p) && ownTitles[p]->text().trimmed().isEmpty() && Limit(p) > 0)
				limit = limit == 0 ? Limit(p) : std::min(limit, Limit(p));
		const bool tooLong = limit > 0 && length > limit;
		counter->setText(limit > 0 ? QStringLiteral("%1 / %2").arg(length).arg(limit)
					   : QString::number(length));
		counter->setStyleSheet(tooLong ? QStringLiteral("color: #ff6060; font-weight: bold;") : QString());

		bool somethingToDo = false;
		for (int p = 0; p < PlatformCount; p++) {
			if (!Ticked(p))
				continue;
			if (!TitleFor(p).isEmpty())
				somethingToDo = true;
			if (p == PlatformYouTube ? !youtubeCategory->currentData().toString().isEmpty()
						 : !name.isEmpty())
				somethingToDo = true;
			if (p == PlatformYouTube && !Privacy().isEmpty())
				somethingToDo = true;
		}

		const bool busy = !requestId.isEmpty();
		const bool usable = bot->Ready() && installed;
		form->setEnabled(usable && !busy);
		platformBox->setEnabled(usable && !busy);
		takeCurrent->setEnabled(usable && !busy && !ChatHub::Instance()->Info().isEmpty());
		apply->setEnabled(usable && !busy && anyTicked && somethingToDo && !tooLong);
		apply->setText(busy ? T("Info.Sending") : T("Info.Apply"));
		if (!bot->Ready())
			apply->setToolTip(T("Info.NotConnected"));
		else if (!installed)
			apply->setToolTip(T("Info.ActionMissingShort"));
		else
			apply->setToolTip(QString());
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

	static QString CurrentBroadcast()
	{
		for (const StreamInfoEntry &e : ChatHub::Instance()->Info())
			if (e.platform == PlatformYouTube)
				return e.key;
		return QString();
	}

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
		if (store.autoPrivacy.isEmpty() || privacy.isEmpty() || status == QLatin1String("complete") ||
		    store.autoHandled.contains(broadcast) || !bot->CanSetPrivacy())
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
		result->setText(line);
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
		storeFile = InfoStore::File();
		store.Load();
		autoRequests.clear();
		autoTries.clear();
		autoPrivacy->setCurrentIndex(std::max(0, autoPrivacy->findData(store.autoPrivacy)));
		FillPresets(QString());
		UpdateState();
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
		const InfoPreset &p = store.presets[index - 1];
		title->setText(p.title);
		category->setText(p.category.name);
		if (!p.category.id.isEmpty())
			found.insert(p.category.name.toLower(), p.category);
		const int yt = youtubeCategory->findData(p.youtubeCategory);
		youtubeCategory->setCurrentIndex(yt > 0 ? yt : 0);
		youtubePrivacy->setCurrentIndex(std::max(0, youtubePrivacy->findData(p.youtubePrivacy)));
		for (int i = 0; i < PlatformCount; i++) {
			ownTitles[i]->setText(p.ownTitles[i]);
			ticks[i]->setChecked(p.platforms[i]);
		}
		result->clear();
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
		InfoPreset p;
		p.name = name;
		p.title = title->text();
		p.category = Known(category->text());
		p.youtubeCategory = youtubeCategory->currentData().toString();
		p.youtubePrivacy = youtubePrivacy->currentData().toString();
		for (int i = 0; i < PlatformCount; i++) {
			p.ownTitles[i] = ownTitles[i]->text();
			p.platforms[i] = ticks[i]->isChecked();
		}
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

	/* ---- Current values, sending, results ---- */

	/* Fills the fields with what the platforms show now. Not the visibility: taken over
	 * as "private", the next change of the title would hide a stream made public since */
	void TakeCurrent()
	{
		const QList<StreamInfoEntry> entries = ChatHub::Instance()->Info();
		QString mainTitle, mainCategory;
		for (int p : {PlatformTwitch, PlatformKick, PlatformYouTube})
			for (const StreamInfoEntry &e : entries)
				if (e.platform == p) {
					if (mainTitle.isEmpty())
						mainTitle = e.title;
					if (mainCategory.isEmpty() && p != PlatformYouTube)
						mainCategory = e.categoryName;
				}
		title->setText(mainTitle);
		category->setText(mainCategory);
		for (int p = 0; p < PlatformCount; p++)
			ownTitles[p]->clear();
		for (const StreamInfoEntry &e : entries) {
			if (!e.title.isEmpty() && e.title != mainTitle)
				ownTitles[e.platform]->setText(e.title);
			if (e.platform == PlatformYouTube) {
				const int index = youtubeCategory->findData(e.categoryName);
				youtubeCategory->setCurrentIndex(index > 0 ? index : 0);
			}
		}
		result->clear();
	}

	void Apply()
	{
		if (!apply->isEnabled())
			return;
		StreamerBot::InfoChange change;
		change.title = title->text();
		change.category = category->text();
		change.youtubeCategory = youtubeCategory->currentData().toString();
		if (Ticked(PlatformYouTube))
			change.youtubePrivacy = Privacy();
		for (int p = 0; p < PlatformCount; p++) {
			change.platforms[p] = Ticked(p);
			change.ownTitle[p] = ownTitles[p]->text();
		}
		/* Picked from Twitch's list: set by id, so the right one is found for sure */
		sentCategory = Known(change.category);
		if (Ticked(PlatformTwitch))
			change.twitchCategoryId = sentCategory.id;
		requestId = StreamerBot::Instance()->ChangeInfo(change);
		result->setText(requestId.isEmpty() ? QStringLiteral("<span style=\"color:#ff6060\">%1</span>")
							      .arg(Esc(T("Info.NotConnected")))
						    : QString());
		UpdateState();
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

	void ShowResults(const QJsonObject &results)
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
			const QString privacyStatus =
				r.value(QStringLiteral("privacy")).toString(QStringLiteral("skipped"));
			if (privacyStatus != QLatin1String("skipped"))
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
		result->setText(lines.isEmpty() ? Esc(T("Info.NoPlatform")) : lines.join(QStringLiteral("<br>")));
	}

	QToolButton *toggle;
	QWidget *body;
	QWidget *missing;
	QLabel *missingText;
	QLabel *copied;
	QWidget *form;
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
	QLabel *youtubeLabel;
	QComboBox *youtubeCategory;
	QLabel *privacyLabel;
	QComboBox *youtubePrivacy;
	QLabel *autoPrivacyLabel;
	QComboBox *autoPrivacy;
	QLabel *autoPrivacyNote;
	QWidget *platformBox;
	QCheckBox *ticks[PlatformCount];
	QLineEdit *ownTitles[PlatformCount];
	QLabel *noPlatform;
	QPushButton *takeCurrent;
	QPushButton *apply;
	QLabel *result;

	InfoStore store;
	QString storeFile;
	/* The change waiting for Streamer.bot's answer, and its category */
	QString requestId;
	CategoryEntry sentCategory;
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

QWidget *CreateStreamInfoEditor(QWidget *parent)
{
	return new StreamInfoEditor(parent);
}
