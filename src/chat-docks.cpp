/*
DragonCast - multistreaming plugin for OBS Studio
Copyright (C) 2026 RedDragonNode

This program is free software; you can redistribute it and/or modify
it under the terms of the GNU General Public License as published by
the Free Software Foundation; either version 2 of the License, or
(at your option) any later version.
*/

#include "chat-docks.hpp"
#include "streamerbot.hpp"
#include "plugin-icons.hpp"
#include "net-http.hpp"
#include "third_party/browser-panel.hpp"

#include <obs-module.h>
#include <obs-frontend-api.h>
#include <plugin-support.h>

#include <QCheckBox>
#include <QClipboard>
#include <QCloseEvent>
#include <QToolButton>
#include <QFrame>
#include <QGridLayout>
#include <QComboBox>
#include <QGuiApplication>
#include <QMainWindow>
#include <QJsonObject>
#include <QJsonDocument>
#include <QDir>
#include <QHash>
#include <QDockWidget>
#include <QScreen>
#include <QWindow>
#include <QCompleter>
#include <QDesktopServices>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QScrollArea>
#include <QScrollBar>
#include <QSplitter>
#include <QFile>
#include <QSet>
#include <QStringListModel>
#include <QTabBar>
#include <QTabWidget>
#include <QTextBrowser>
#include <QTimer>
#include <QUrl>
#include <QVBoxLayout>
#include <QFormLayout>
#include <QMenu>
#include <QSpinBox>
#include <QTextBlock>
#include <QTextBlockFormat>
#include <QTextCursor>
#include <QToolButton>
#include <QFrame>
#include <QGridLayout>
#include <QWidgetAction>
#include <QApplication>
#include <QImage>
#include <QRegularExpression>
#include <QFileInfo>

#include <algorithm>
#include <memory>

static QString T(const char *key)
{
	return QString::fromUtf8(obs_module_text(key));
}

static QString Esc(const QString &text)
{
	return text.toHtmlEscaped();
}

/* Streamer.bot brings the platforms signed in there */
static bool AnyAccount()
{
	return StreamerBot::Instance()->Active();
}

static QString PlatformTag(int platform)
{
	static const char *shortNames[] = {"TW", "YT", "K"};
	return QStringLiteral("<span style=\"color:%1;font-weight:bold\">%2</span>")
		.arg(AccountManager::Color(platform).name(), QString::fromLatin1(shortNames[platform]));
}

static QTextBrowser *CreateLog(QWidget *parent)
{
	auto *log = new QTextBrowser(parent);
	log->setOpenExternalLinks(true);
	log->setReadOnly(true);
	log->document()->setMaximumBlockCount(500);
	log->document()->setDocumentMargin(4);
	return log;
}

/* Keeps the view at the bottom unless the user scrolled up */
static void AppendHtml(QTextBrowser *log, const QString &html)
{
	QScrollBar *bar = log->verticalScrollBar();
	const bool atEnd = bar->value() >= bar->maximum() - 4;
	log->append(html);
	if (atEnd)
		bar->setValue(bar->maximum());
}

QWidget *CreateNoAccountHint(QWidget *parent, std::function<void()> openSettings, const char *textKey)
{
	auto *hint = new QWidget(parent);
	auto *layout = new QVBoxLayout(hint);
	auto *label = new QLabel(T(textKey), hint);
	label->setWordWrap(true);
	label->setAlignment(Qt::AlignCenter);
	auto *button = new QPushButton(T("Chat.OpenAccounts"), hint);
	layout->addStretch(1);
	layout->addWidget(label);
	layout->addWidget(button, 0, Qt::AlignCenter);
	layout->addStretch(1);
	QObject::connect(button, &QPushButton::clicked, hint, [openSettings]() {
		if (openSettings)
			openSettings();
	});
	return hint;
}

/* ======================================================================== */

ActivityDock::ActivityDock(std::function<void()> openSettings, QWidget *parent) : QWidget(parent)
{
	auto *layout = new QVBoxLayout(this);
	layout->setContentsMargins(4, 4, 4, 4);
	hint = CreateNoAccountHint(this, openSettings);
	layout->addWidget(hint, 1);
	log = CreateLog(this);
	layout->addWidget(log, 1);
	web = new PopoutChat(FeedActivity, openSettings, this);
	layout->addWidget(web, 1);

	ChatHub *hub = ChatHub::Instance();
	for (const ActivityEvent &e : hub->Activities())
		Append(e);
	connect(hub, &ChatHub::ActivityReceived, this, &ActivityDock::Append);
	connect(AccountManager::Instance(), &AccountManager::MultiChatChanged, this, &ActivityDock::UpdateState);
	connect(AccountManager::Instance(), &AccountManager::StreamerBotChanged, this, &ActivityDock::UpdateState);
	UpdateState();
}

void ActivityDock::CloseBrowser()
{
	web->CloseBrowser();
}

void ActivityDock::UpdateState()
{
	/* Streamer.bot's events win over the activity link */
	const bool link = !StreamerBot::Instance()->Active() &&
			  !AccountManager::Instance()->FeedUrl(FeedActivity).isEmpty();
	web->setVisible(link);
	const bool any = !link && AnyAccount();
	hint->setVisible(!link && !any);
	log->setVisible(any);
	layout()->setContentsMargins(link ? QMargins() : QMargins(4, 4, 4, 4));
	if (any && log->document()->isEmpty())
		log->setPlaceholderText(T("Activity.Empty"));
}

void ActivityDock::Append(const ActivityEvent &e)
{
	struct Kind {
		const char *type;
		const char *icon;
		const char *color;
	};
	static const Kind kinds[] = {
		{"follow", "♥", "#ff5c8a"}, {"sub", "★", "#4aa3ff"},       {"resub", "★", "#4aa3ff"},
		{"gift", "🎁", "#b084ff"},  {"cheer", "◆", "#c77dff"},     {"raid", "⚑", "#ff9f40"},
		{"redeem", "◉", "#40c4ff"}, {"superchat", "$", "#ffc107"}, {"sticker", "$", "#ffc107"},
		{"member", "★", "#2ecc71"}, {"milestone", "★", "#2ecc71"},
	};
	QString icon = QStringLiteral("•");
	QString color = QStringLiteral("#ccc");
	for (const Kind &k : kinds) {
		if (e.type == QLatin1String(k.type)) {
			icon = QString::fromUtf8(k.icon);
			color = QString::fromLatin1(k.color);
		}
	}
	const QString label = T(QStringLiteral("Activity.Type.%1").arg(e.type).toUtf8().constData());
	QString html = QStringLiteral("%1 <span style=\"color:#888\">%2</span> <span style=\"color:%3\">%4 %5</span> "
				      "<b>%6</b>")
			       .arg(PlatformTag(e.platform), e.time.toString(QStringLiteral("HH:mm")), color, icon,
				    Esc(label), Esc(e.user));
	if (!e.detail.isEmpty())
		html += QStringLiteral(" <span style=\"color:#aaa\">%1</span>").arg(Esc(e.detail));
	log->setPlaceholderText(QString());
	AppendHtml(log, html);
}

/* ======================================================================== */

/* One platform: live state and viewers, title and category as Streamer.bot
 * reports them (changed on the platform itself) */
class StreamInfoRow : public QWidget {
public:
	explicit StreamInfoRow(const StreamInfoEntry &e, QWidget *parent) : QWidget(parent)
	{
		auto *layout = new QVBoxLayout(this);
		layout->setContentsMargins(0, 4, 0, 8);
		layout->setSpacing(3);
		header = new QLabel(this);
		layout->addWidget(header);
		details = new QLabel(this);
		details->setWordWrap(true);
		details->setTextInteractionFlags(Qt::TextSelectableByMouse);
		layout->addWidget(details);
		Update(e);
	}

	void Update(const StreamInfoEntry &e)
	{
		QString name = AccountManager::Name(e.platform);
		if (!e.label.isEmpty())
			name += QStringLiteral(" – ") + e.label;
		QString live = e.live ? QStringLiteral("<span style=\"color:#ff4040\">● %1</span>").arg(T("Info.Live"))
				      : QStringLiteral("<span style=\"color:#888\">%1</span>").arg(T("Info.Offline"));
		if (e.live && e.viewers >= 0)
			live += QStringLiteral(" · ") + T("Info.Viewers").arg(e.viewers);
		header->setText(QStringLiteral("<span style=\"color:%1\">●</span> <b>%2</b> &nbsp; %3")
					.arg(AccountManager::Color(e.platform).name(), Esc(name), live));
		QStringList parts;
		if (!e.title.isEmpty())
			parts << QStringLiteral("<b>%1</b>").arg(Esc(e.title));
		if (!e.categoryName.isEmpty())
			parts << Esc(e.categoryName);
		details->setText(
			parts.isEmpty()
				? QStringLiteral("<span style=\"color:#888\">%1</span>").arg(Esc(T("Sb.InfoWaiting")))
				: parts.join(QStringLiteral("<br>")));
	}

private:
	QLabel *header;
	QLabel *details;
};

/* Changes title and category on every platform at once, through the action
 * "DragonCast Stream-Info" in Streamer.bot (see streamerbot/StreamInfoAction.cs) */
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

		/* The action is not in Streamer.bot yet */
		missing = new QWidget(body);
		auto *missingLayout = new QVBoxLayout(missing);
		missingLayout->setContentsMargins(0, 0, 0, 0);
		auto *missingText = new QLabel(T("Info.ActionMissing"), missing);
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
		auto *titleRow = new QHBoxLayout();
		title = new QLineEdit(form);
		title->setClearButtonEnabled(true);
		counter = new QLabel(form);
		counter->setMinimumWidth(counter->fontMetrics().horizontalAdvance(QStringLiteral("000 / 000")));
		counter->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
		titleRow->addWidget(title, 1);
		titleRow->addWidget(counter);
		formLayout->addRow(T("Info.Title"), titleRow);
		category = new QLineEdit(form);
		category->setClearButtonEnabled(true);
		category->setPlaceholderText(T("Info.CategoryHint"));
		formLayout->addRow(T("Info.Category"), category);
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
		connect(youtubeCategory, &QComboBox::currentIndexChanged, this, [this]() { UpdateState(); });
		connect(copy, &QPushButton::clicked, this, [this]() { CopyImport(); });
		connect(check, &QPushButton::clicked, this, []() { StreamerBot::Instance()->CheckAction(); });
		connect(takeCurrent, &QPushButton::clicked, this, [this]() { TakeCurrent(); });
		connect(apply, &QPushButton::clicked, this, [this]() { Apply(); });

		StreamerBot *bot = StreamerBot::Instance();
		connect(bot, &StreamerBot::ActionChanged, this, [this]() { UpdateState(); });
		connect(bot, &StreamerBot::StatusChanged, this, [this]() { UpdateState(); });
		connect(ChatHub::Instance(), &ChatHub::InfoChanged, this, [this]() { UpdateState(); });
		connect(bot, &StreamerBot::InfoChangeResult, this,
			[this](const QString &id, const QJsonObject &results) {
				if (id != requestId)
					return;
				requestId.clear();
				ShowResults(results);
				UpdateState();
			});
		connect(bot, &StreamerBot::InfoChangeFailed, this, [this](const QString &id, const QString &error) {
			if (id != requestId)
				return;
			requestId.clear();
			result->setText(QStringLiteral("<span style=\"color:#ff6060\">%1</span>").arg(Esc(error)));
			UpdateState();
		});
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

	void UpdateState()
	{
		StreamerBot *bot = StreamerBot::Instance();
		const bool installed = bot->Action() == StreamerBot::ActionInstalled;
		missing->setVisible(bot->Ready() && bot->Action() == StreamerBot::ActionMissing);
		if (installed)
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
						 : !category->text().trimmed().isEmpty())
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

	/* Fills the fields with what the platforms show now */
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
		for (int p = 0; p < PlatformCount; p++) {
			change.platforms[p] = Ticked(p);
			change.ownTitle[p] = ownTitles[p]->text();
		}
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
		static const char *keys[PlatformCount] = {"twitch", "youtube", "kick"};
		QStringList lines;
		for (int p : order) {
			const QJsonObject r = results.value(QString::fromLatin1(keys[p])).toObject();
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
			QString line = QStringLiteral("<b style=\"color:%1\">%2</b>: %3")
					       .arg(AccountManager::Color(p).lighter(130).name(),
						    Esc(AccountManager::Name(p)), parts.join(QStringLiteral(" · ")));
			const QString error = r.value(QStringLiteral("error")).toString();
			if (!error.isEmpty())
				line += QStringLiteral(" <span style=\"color:#aaa\">(%1)</span>").arg(Esc(error));
			lines << line;
		}
		result->setText(lines.isEmpty() ? Esc(T("Info.NoPlatform")) : lines.join(QStringLiteral("<br>")));
	}

	QToolButton *toggle;
	QWidget *body;
	QWidget *missing;
	QLabel *copied;
	QWidget *form;
	QLineEdit *title;
	QLabel *counter;
	QLineEdit *category;
	QLabel *youtubeLabel;
	QComboBox *youtubeCategory;
	QWidget *platformBox;
	QCheckBox *ticks[PlatformCount];
	QLineEdit *ownTitles[PlatformCount];
	QLabel *noPlatform;
	QPushButton *takeCurrent;
	QPushButton *apply;
	QLabel *result;
	/* The change waiting for Streamer.bot's answer */
	QString requestId;
};

StreamInfoDock::StreamInfoDock(std::function<void()> openSettings, QWidget *parent) : QWidget(parent)
{
	auto *layout = new QVBoxLayout(this);
	layout->setContentsMargins(4, 4, 4, 4);
	hint = CreateNoAccountHint(this, openSettings);
	layout->addWidget(hint, 1);

	content = new QWidget(this);
	auto *contentLayout = new QVBoxLayout(content);
	contentLayout->setContentsMargins(0, 0, 0, 0);

	auto *scroll = new QScrollArea(content);
	scroll->setWidgetResizable(true);
	scroll->setFrameShape(QFrame::NoFrame);
	auto *inner = new QWidget(scroll);
	auto *innerLayout = new QVBoxLayout(inner);
	innerLayout->setContentsMargins(0, 0, 0, 0);
	rows = new QVBoxLayout();
	rows->setContentsMargins(0, 0, 0, 0);
	innerLayout->addLayout(rows);
	/* In the scroll area too, so a small dock still reaches the results */
	innerLayout->addWidget(new StreamInfoEditor(inner));
	innerLayout->addStretch(1);
	scroll->setWidget(inner);
	contentLayout->addWidget(scroll, 1);
	layout->addWidget(content, 1);

	connect(ChatHub::Instance(), &ChatHub::InfoChanged, this, &StreamInfoDock::Rebuild);
	connect(AccountManager::Instance(), &AccountManager::StreamerBotChanged, this, &StreamInfoDock::Rebuild);
	Rebuild();
}

void StreamInfoDock::Rebuild()
{
	const bool any = AnyAccount();
	hint->setVisible(!any);
	content->setVisible(any);

	const QList<StreamInfoEntry> entries = ChatHub::Instance()->Info();
	QSet<QString> keys;
	int index = 0;
	for (const StreamInfoEntry &e : entries) {
		const QString key = QString::number(e.platform);
		keys.insert(key);
		StreamInfoRow *row = rowByKey.value(key);
		if (!row) {
			row = new StreamInfoRow(e, rows->parentWidget());
			rowByKey.insert(key, row);
		} else {
			row->Update(e);
		}
		rows->insertWidget(index++, row);
	}
	for (auto it = rowByKey.begin(); it != rowByKey.end();) {
		if (!keys.contains(it.key())) {
			it.value()->deleteLater();
			it = rowByKey.erase(it);
		} else {
			++it;
		}
	}
}

/* ======================================================================== */

static QCef *Cef()
{
	static QCef *cef = nullptr;
	static bool tried = false;
	if (!tried) {
		tried = true;
		cef = obs_browser_init_panel();
		if (!cef)
			obs_log(LOG_WARNING, "OBS browser panel not available (module %s)",
				obs_get_module("obs-browser") ? "found" : "missing");
		/* init_browser() is false while it still starts CEF: wait like OBS does */
		if (cef && !cef->init_browser() && !cef->wait_for_browser_init()) {
			obs_log(LOG_WARNING, "OBS browser could not be started");
			delete cef;
			cef = nullptr;
		}
	}
	return cef;
}

static QCefCookieManager *Cookies()
{
	static QCefCookieManager *cookies = nullptr;
	if (!cookies && Cef())
		cookies = Cef()->create_cookie_manager("dragoncast_chat", true);
	return cookies;
}

/* The profile's folder name: unique and safe as a file name */
static QString ProfileKey()
{
	char *dir = obs_frontend_get_current_profile_path();
	const QString key = dir ? QDir(QString::fromUtf8(dir)).dirName() : QString();
	bfree(dir);
	return key;
}

/* SleepyChat sign-in per OBS profile: each channel its own account */
static QCefCookieManager *ProfileCookies(const QString &key)
{
	static QHash<QString, QCefCookieManager *> managers;
	if (!managers.contains(key) && Cef())
		managers.insert(key, Cef()->create_cookie_manager(("dragoncast_sleepychat_" +
								   (key.isEmpty() ? QStringLiteral("default") : key))
									  .toStdString(),
								  true));
	return managers.value(key);
}

/* Where the SleepyChat dock was when it was last closed */
static QString SleepyPlacementFile()
{
	char *path = obs_module_config_path("sleepychat-dock.json");
	const QString file = QString::fromUtf8(path);
	bfree(path);
	return file;
}

namespace {

/* A dock of its own, so right-click placing works as on every dock, but not
 * registered with OBS: it is not listed under Docks and opens only from the
 * settings */
class SleepyChatDock : public QDockWidget {
public:
	explicit SleepyChatDock(QMainWindow *mainWindow) : QDockWidget(mainWindow), profileKey(ProfileKey())
	{
		setObjectName(QStringLiteral("dragoncast-sleepychat"));
		setAttribute(Qt::WA_DeleteOnClose);
		setFeatures(QDockWidget::DockWidgetClosable | QDockWidget::DockWidgetMovable |
			    QDockWidget::DockWidgetFloatable);
		char *profile = obs_frontend_get_current_profile();
		setWindowTitle(QStringLiteral("SleepyChat – %1").arg(QString::fromUtf8(profile ? profile : "")));
		bfree(profile);

		auto *content = new QWidget(this);
		auto *layout = new QVBoxLayout(content);
		layout->setContentsMargins(0, 0, 0, 0);
		if (Cef())
			browser = Cef()->create_widget(content, "https://sleepychat.org/dashboard",
						       ProfileCookies(profileKey));
		if (browser) {
			layout->addWidget(browser);
		} else {
			auto *label = new QLabel(T("KickChat.NoBrowser"), content);
			label->setAlignment(Qt::AlignCenter);
			layout->addWidget(label);
		}
		setWidget(content);
	}

	/* Back where it was closed; the first time floating in the middle */
	void Restore(QMainWindow *mainWindow, QWidget *near)
	{
		QFile file(SleepyPlacementFile());
		const QJsonObject o = file.open(QIODevice::ReadOnly) ? QJsonDocument::fromJson(file.readAll()).object()
								     : QJsonObject();
		const int area = o.value(QStringLiteral("area")).toInt(Qt::RightDockWidgetArea);
		mainWindow->addDockWidget(Qt::DockWidgetArea(area), this);
		if (o.isEmpty() || o.value(QStringLiteral("floating")).toBool(true)) {
			setFloating(true);
			QRect g(o.value(QStringLiteral("x")).toInt(), o.value(QStringLiteral("y")).toInt(),
				o.value(QStringLiteral("w")).toInt(1200), o.value(QStringLiteral("h")).toInt(800));
			if (o.isEmpty()) {
				QWidget *anchor = near ? near : mainWindow;
				g.moveCenter(anchor->geometry().center());
			}
			/* Not off every screen (a monitor may be gone) */
			if (!QGuiApplication::screenAt(g.center()))
				g.moveCenter(mainWindow->geometry().center());
			setGeometry(g);
		} else {
			const bool sideArea = area == Qt::LeftDockWidgetArea || area == Qt::RightDockWidgetArea;
			const int extent = o.value(sideArea ? QStringLiteral("w") : QStringLiteral("h")).toInt(400);
			mainWindow->resizeDocks({this}, {extent}, sideArea ? Qt::Horizontal : Qt::Vertical);
		}
	}

	const QString profileKey;
	/* Closed docks delete themselves a moment later and their browser is
	 * gone: they must never be shown again */
	bool closed = false;

protected:
	void closeEvent(QCloseEvent *event) override
	{
		closed = true;
		SavePlacement();
		if (browser)
			browser->closeBrowser();
		QDockWidget::closeEvent(event);
	}

private:
	void SavePlacement()
	{
		auto *mainWindow = qobject_cast<QMainWindow *>(parentWidget());
		QJsonObject o;
		o.insert(QStringLiteral("floating"), isFloating());
		o.insert(QStringLiteral("area"),
			 mainWindow ? (int)mainWindow->dockWidgetArea(this) : (int)Qt::RightDockWidgetArea);
		o.insert(QStringLiteral("x"), geometry().x());
		o.insert(QStringLiteral("y"), geometry().y());
		o.insert(QStringLiteral("w"), width());
		o.insert(QStringLiteral("h"), height());
		QFile file(SleepyPlacementFile());
		if (file.open(QIODevice::WriteOnly | QIODevice::Truncate))
			file.write(QJsonDocument(o).toJson());
	}

	QPointer<QCefWidget> browser;
};

QPointer<SleepyChatDock> sleepyDock;

} // namespace

void OpenSleepyChatWindow(QWidget *parent)
{
	auto *mainWindow = static_cast<QMainWindow *>(obs_frontend_get_main_window());
	if (!sleepyDock || sleepyDock->closed) {
		sleepyDock = new SleepyChatDock(mainWindow);
		sleepyDock->Restore(mainWindow, parent ? parent->window() : nullptr);
	}
	sleepyDock->show();
	sleepyDock->raise();
	sleepyDock->activateWindow();
}

bool SleepyChatWindowOpen()
{
	return sleepyDock && !sleepyDock->closed && sleepyDock->isVisible();
}

QWidget *ToggleSleepyChatWindow(QWidget *parent)
{
	if (SleepyChatWindowOpen()) {
		sleepyDock->close();
		return nullptr;
	}
	OpenSleepyChatWindow(parent);
	return sleepyDock;
}

void SleepyChatProfileChanged()
{
	if (!sleepyDock || sleepyDock->closed || sleepyDock->profileKey == ProfileKey())
		return;
	/* Reopen in the same place with the new profile's sign-in: a new dock,
	 * the old one deletes itself */
	SleepyChatDock *old = sleepyDock;
	sleepyDock = nullptr;
	old->close();
	OpenSleepyChatWindow(nullptr);
}

void CloseSleepyChatWindow()
{
	if (sleepyDock && !sleepyDock->closed)
		sleepyDock->close();
}

/* Font size and line spacing of the multi-chat, the same in every profile */
struct ChatLook {
	int fontSize = 10;
	int spacing = 4;
};

static QString ChatLookFile()
{
	char *path = obs_module_config_path("multichat.json");
	const QString file = QString::fromUtf8(path ? path : "");
	bfree(path);
	return file;
}

static ChatLook LoadChatLook()
{
	ChatLook look;
	QFile file(ChatLookFile());
	if (file.open(QIODevice::ReadOnly)) {
		const QJsonObject o = QJsonDocument::fromJson(file.readAll()).object();
		look.fontSize = std::clamp(o.value(QStringLiteral("font_size")).toInt(look.fontSize), 6, 40);
		look.spacing = std::clamp(o.value(QStringLiteral("spacing")).toInt(look.spacing), 0, 30);
	}
	return look;
}

static void SaveChatLook(const ChatLook &look)
{
	const QString path = ChatLookFile();
	QDir().mkpath(QFileInfo(path).absolutePath());
	QFile file(path);
	if (file.open(QIODevice::WriteOnly | QIODevice::Truncate))
		file.write(QJsonDocument(QJsonObject{{QStringLiteral("font_size"), look.fontSize},
						     {QStringLiteral("spacing"), look.spacing}})
				   .toJson());
}

/* Font size on the whole log, spacing under every message */
static void ApplyChatLook(QTextBrowser *log, const ChatLook &look)
{
	QFont f = log->font();
	f.setPointSize(look.fontSize);
	log->setFont(f);
	log->document()->setDefaultFont(f);
	QTextCursor cursor(log->document());
	cursor.select(QTextCursor::Document);
	QTextBlockFormat format;
	format.setBottomMargin(look.spacing);
	cursor.mergeBlockFormat(format);
}

/* ---- Pictures in the chat: platform logos, badges and emotes ----------- */

namespace {
struct ChatImageCache {
	QHash<QString, QImage> images;
	QSet<QString> loading;
	QList<QPointer<QTextBrowser>> logs;
};
} // namespace

static ChatImageCache &ImageCache()
{
	static ChatImageCache cache;
	return cache;
}

static QString PlatformLogoUrl(int platform)
{
	static const char *ids[] = {"twitch", "youtube", "kick"};
	return QStringLiteral("dcplat:%1").arg(QString::fromLatin1(ids[platform]));
}

/* The log shows pictures from the cache; the platform logos are the plugin's own */
static void AddImageResources(QTextBrowser *log)
{
	ChatImageCache &c = ImageCache();
	static const char *files[] = {"icons/plat-twitch.svg", "icons/plat-youtube.svg", "icons/plat-kick.svg"};
	for (int p = 0; p < PlatformCount; p++)
		log->document()->addResource(QTextDocument::ImageResource, QUrl(PlatformLogoUrl(p)),
					     PluginIcon(files[p]).pixmap(64, 64).toImage());
	for (auto it = c.images.begin(); it != c.images.end(); ++it)
		log->document()->addResource(QTextDocument::ImageResource, QUrl(it.key()), it.value());
}

static void RegisterImageLog(QTextBrowser *log)
{
	ImageCache().logs.append(log);
	AddImageResources(log);
}

/* Loaded once for every log; shown as soon as it is there */
static void UseImage(QTextBrowser *log, const QString &url)
{
	ChatImageCache &c = ImageCache();
	if (c.images.contains(url)) {
		log->document()->addResource(QTextDocument::ImageResource, QUrl(url), c.images.value(url));
		return;
	}
	if (c.loading.contains(url) || !url.startsWith(QLatin1String("http")))
		return;
	c.loading.insert(url);
	HttpRequest request;
	request.url = url;
	Http::Async(request, qApp, [url](const HttpResponse &response) {
		ChatImageCache &c = ImageCache();
		c.loading.remove(url);
		QImage image;
		if (response.Ok())
			image.loadFromData(response.body);
		if (image.isNull()) {
			image = QImage(1, 1, QImage::Format_ARGB32);
			image.fill(Qt::transparent);
		}
		c.images.insert(url, image);
		for (const QPointer<QTextBrowser> &log : c.logs) {
			if (!log)
				continue;
			QTextDocument *doc = log->document();
			doc->addResource(QTextDocument::ImageResource, QUrl(url), image);
			doc->markContentsDirty(0, doc->characterCount());
			log->viewport()->update();
		}
	});
}

static QString ImgTag(QTextBrowser *log, const QString &url, int height, const QString &title = QString())
{
	UseImage(log, url);
	return QStringLiteral("<img src=\"%1\" height=\"%2\" style=\"vertical-align: middle\" title=\"%3\"> ")
		.arg(url.toHtmlEscaped())
		.arg(height)
		.arg(title.toHtmlEscaped());
}

/* The text with emotes as pictures (by their word, and Kick's [emote:id:name]) */
static QString TextWithEmotes(QTextBrowser *log, const ChatMessage &m, int height)
{
	QHash<QString, QString> byName;
	for (const ChatImage &e : m.emotes)
		if (!e.name.isEmpty() && !e.url.isEmpty())
			byName.insert(e.name, e.url);
	static const QRegularExpression kickEmote(QStringLiteral("\\[emote:(\\d+):([^\\]]*)\\]"));
	QString out;
	int pos = 0;
	auto words = [&](const QString &part) {
		const QStringList list = part.split(QLatin1Char(' '));
		for (int i = 0; i < list.size(); i++) {
			if (i > 0)
				out += QLatin1Char(' ');
			const QString url = byName.value(list[i]);
			out += url.isEmpty() ? Esc(list[i]) : ImgTag(log, url, height, list[i]).trimmed();
		}
	};
	auto it = kickEmote.globalMatch(m.text);
	while (it.hasNext()) {
		const QRegularExpressionMatch match = it.next();
		words(m.text.mid(pos, match.capturedStart() - pos));
		out += ImgTag(log, QStringLiteral("https://files.kick.com/emotes/%1/fullsize").arg(match.captured(1)),
			      height, match.captured(2))
			       .trimmed();
		pos = match.capturedEnd();
	}
	words(m.text.mid(pos));
	return out;
}

/* Chat of every platform Streamer.bot delivers, with a line to write back */
static QWidget *CreateHubChat(QWidget *parent)
{
	auto *box = new QWidget(parent);
	auto *layout = new QVBoxLayout(box);
	layout->setContentsMargins(4, 4, 4, 4);

	auto *state = new QLabel(box);
	state->setStyleSheet(QStringLiteral("color:#888"));
	layout->addWidget(state);
	auto updateState = [state]() {
		state->setText(QStringLiteral("Streamer.bot: ") + StreamerBot::Instance()->Status());
	};
	updateState();
	QObject::connect(StreamerBot::Instance(), &StreamerBot::StatusChanged, state, updateState);

	QTextBrowser *log = CreateLog(box);
	log->setPlaceholderText(T("Sb.ChatEmpty"));
	layout->addWidget(log, 1);
	auto look = std::make_shared<ChatLook>(LoadChatLook());
	ApplyChatLook(log, *look);
	RegisterImageLog(log);

	auto append = [log, look](const ChatMessage &m) {
		const QString color = m.color.isEmpty() ? AccountManager::Color(m.platform).name() : m.color;
		/* Pictures as high as the text (points to pixels) */
		const int h = qRound(look->fontSize * 1.45);
		QString html = QStringLiteral("<span style=\"color:#888\">%1</span> ")
				       .arg(m.time.toString(QStringLiteral("HH:mm")));
		html += ImgTag(log, PlatformLogoUrl(m.platform), h, AccountManager::Name(m.platform));
		for (const ChatImage &b : m.badges)
			if (!b.url.isEmpty())
				html += ImgTag(log, b.url, h, b.name);
		/* No badge pictures (YouTube): the role as a sign */
		if (m.badges.isEmpty() && (m.owner || m.moderator || m.member))
			html += QStringLiteral("<span style=\"color:#ffc107\">%1</span> ")
					.arg(m.owner       ? QStringLiteral("♛")
					     : m.moderator ? QStringLiteral("🔧")
							   : QStringLiteral("★"));
		html += QStringLiteral("<b style=\"color:%1\">%2</b>").arg(color, Esc(m.author));
		if (!m.highlight.isEmpty())
			html += QStringLiteral(" <span style=\"color:#ffc107\">[%1]</span>").arg(Esc(m.highlight));
		html += QStringLiteral(": ") + TextWithEmotes(log, m, h);
		AppendHtml(log, html);
		QTextCursor cursor(log->document()->lastBlock());
		QTextBlockFormat format;
		format.setBottomMargin(look->spacing);
		cursor.mergeBlockFormat(format);
	};
	for (const ChatMessage &m : ChatHub::Instance()->History())
		append(m);
	QObject::connect(ChatHub::Instance(), &ChatHub::MessageReceived, log, append);
	QObject::connect(ChatHub::Instance(), &ChatHub::SendFailed, log, [log](int platform, const QString &error) {
		AppendHtml(log, QStringLiteral("<span style=\"color:#ff6b6b\">%1</span>")
					.arg(Esc(T("Chat.SendFailed").arg(AccountManager::Name(platform), error))));
	});

	auto *row = new QHBoxLayout();
	auto *target = new QComboBox(box);
	target->addItem(T("Chat.ToAll"), -1);
	for (int p = 0; p < PlatformCount; p++)
		target->addItem(AccountManager::Name(p), p);
	auto *input = new QLineEdit(box);
	input->setPlaceholderText(T("Chat.Placeholder"));
	auto *send = new QPushButton(T("Chat.Send"), box);

	/* Font size and spacing, right in the dock */
	auto *lookButton = new QToolButton(box);
	lookButton->setText(QStringLiteral("Aa"));
	lookButton->setToolTip(T("Sb.Look"));
	lookButton->setPopupMode(QToolButton::InstantPopup);
	/* No menu arrow next to the icon */
	lookButton->setStyleSheet(QStringLiteral("QToolButton::menu-indicator { image: none; width: 0px; }"));
	auto *menu = new QMenu(lookButton);
	auto *panel = new QWidget(menu);
	auto *form = new QFormLayout(panel);
	form->setContentsMargins(8, 6, 8, 6);
	auto *size = new QSpinBox(panel);
	size->setRange(6, 40);
	size->setSuffix(QStringLiteral(" pt"));
	size->setValue(look->fontSize);
	auto *gap = new QSpinBox(panel);
	gap->setRange(0, 30);
	gap->setSuffix(QStringLiteral(" px"));
	gap->setValue(look->spacing);
	form->addRow(T("Sb.FontSize"), size);
	form->addRow(T("Sb.Spacing"), gap);
	auto *action = new QWidgetAction(menu);
	action->setDefaultWidget(panel);
	menu->addAction(action);
	lookButton->setMenu(menu);
	auto changed = [log, look, size, gap, append]() {
		look->fontSize = size->value();
		look->spacing = gap->value();
		ApplyChatLook(log, *look);
		SaveChatLook(*look);
		/* Pictures follow the new size */
		/* Clearing drops the pictures as well */
		log->clear();
		AddImageResources(log);
		for (const ChatMessage &m : ChatHub::Instance()->History())
			append(m);
	};
	QObject::connect(size, qOverload<int>(&QSpinBox::valueChanged), box, changed);
	QObject::connect(gap, qOverload<int>(&QSpinBox::valueChanged), box, changed);

	row->addWidget(lookButton);
	row->addWidget(target);
	row->addWidget(input, 1);
	row->addWidget(send);
	layout->addLayout(row);

	/* Streamer.bot takes chat messages only with its WebSocket password */
	auto updateSend = [input, send, target]() {
		StreamerBot *sb = StreamerBot::Instance();
		bool any = false;
		for (int p = 0; p < PlatformCount; p++)
			any = any || sb->CanSend(p);
		const bool needsPassword = sb->Ready() && !any;
		input->setEnabled(!needsPassword);
		send->setEnabled(!needsPassword);
		target->setEnabled(!needsPassword);
		input->setPlaceholderText(needsPassword ? T("Sb.SendNeedsPassword") : T("Chat.Placeholder"));
	};
	updateSend();
	QObject::connect(StreamerBot::Instance(), &StreamerBot::StatusChanged, box, updateSend);
	QObject::connect(ChatHub::Instance(), &ChatHub::InfoChanged, box, updateSend);
	auto doSend = [target, input]() {
		const QString text = input->text().trimmed();
		if (text.isEmpty())
			return;
		ChatHub::Instance()->SendChat(target->currentData().toInt(), text);
		input->clear();
	};
	QObject::connect(send, &QPushButton::clicked, box, doSend);
	QObject::connect(input, &QLineEdit::returnPressed, box, doSend);
	return box;
}

PopoutChat::PopoutChat(const QString &feedId, std::function<void()> openSettings, QWidget *parent)
	: QWidget(parent),
	  feedId(feedId)
{
	layout = new QVBoxLayout(this);
	layout->setContentsMargins(0, 0, 0, 0);
	hint = CreateNoAccountHint(this, openSettings, "MultiChat.NoLink");
	layout->addWidget(hint, 1);
	message = new QLabel(this);
	message->setWordWrap(true);
	message->setAlignment(Qt::AlignCenter);
	layout->addWidget(message, 1);
	external = new QPushButton(T("Chats.OpenExternal"), this);
	layout->addWidget(external, 0, Qt::AlignCenter);
	if (feedId == FeedCombined) {
		hubChat = CreateHubChat(this);
		hubChat->hide();
		layout->addWidget(hubChat, 1);
	}
	connect(AccountManager::Instance(), &AccountManager::StreamerBotChanged, this, &PopoutChat::UpdatePage);
	connect(external, &QPushButton::clicked, this, [this]() { QDesktopServices::openUrl(QUrl(Url())); });
	connect(AccountManager::Instance(), &AccountManager::MultiChatChanged, this, &PopoutChat::UpdatePage);
	UpdatePage();
}

QString PopoutChat::Url() const
{
	return AccountManager::Instance()->FeedUrl(feedId);
}

void PopoutChat::CloseBrowser()
{
	closed = true;
	if (browser) {
		browser->closeBrowser();
		/* Hidden for good: shown again it would restart CEF on a widget
		 * that is about to be deleted */
		browser->hide();
		browser->deleteLater();
	}
}

void PopoutChat::showEvent(QShowEvent *event)
{
	QWidget::showEvent(event);
	UpdatePage();
}

void PopoutChat::UpdatePage()
{
	/* Streamer.bot wins over SleepyChat: its chat right here */
	const bool sb = StreamerBot::Instance()->Active();
	const QString url = sb ? QString() : Url();
	const bool connected = !url.isEmpty();
	const bool useHub = sb && hubChat;
	if (hubChat)
		hubChat->setVisible(useHub);
	hint->setVisible(!connected && !useHub);
	if (!connected) {
		message->hide();
		external->hide();
		if (browser) {
			browser->hide();
			/* Not loading in the background */
			if (!loadedUrl.isEmpty()) {
				browser->setURL("about:blank");
				loadedUrl.clear();
			}
		}
		return;
	}
	/* The browser starts only once the dock is visible */
	if (!isVisible() || closed)
		return;
	if (!browser && Cef()) {
		browser = Cef()->create_widget(this, url.toStdString(), Cookies());
		if (!browser)
			obs_log(LOG_WARNING, "Chat page could not be opened (feed %s)", feedId.toUtf8().constData());
		if (browser)
			layout->addWidget(browser, 1);
		loadedUrl = url;
	} else if (browser && loadedUrl != url) {
		browser->setURL(url.toStdString());
		loadedUrl = url;
	}
	if (browser) {
		browser->show();
		message->hide();
		external->hide();
	} else {
		message->setText(T("KickChat.NoBrowser"));
		message->show();
		external->show();
	}
}
