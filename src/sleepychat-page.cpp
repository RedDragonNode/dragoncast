/*
DragonCast - multistreaming plugin for OBS Studio
Copyright (C) 2026 RedDragonNode

This program is free software; you can redistribute it and/or modify
it under the terms of the GNU General Public License as published by
the Free Software Foundation; either version 2 of the License, or
(at your option) any later version.
*/

#include "sleepychat-page.hpp"
#include "ask.hpp"
#include "accounts.hpp"
#include "chat-docks.hpp"
#include "plugin-icons.hpp"
#include "profile-bar.hpp"
#include "streamerbot.hpp"

#include <obs-module.h>

#include <QCheckBox>
#include <QGridLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QPushButton>
#include <QScrollArea>
#include <QScrollBar>
#include <QTimer>
#include <QUuid>
#include <QVBoxLayout>
#include <QShowEvent>
#include <QFrame>
#include <QToolButton>
#include <QSet>
#include <QMenu>

static QString T(const char *key)
{
	return QString::fromUtf8(obs_module_text(key));
}

namespace {

class SleepyChatPage : public QWidget {
public:
	SleepyChatPage(QWidget *parent, QLabel *title) : QWidget(parent)
	{
		auto *outer = new QVBoxLayout(this);
		outer->setContentsMargins(0, 0, 0, 0);
		outer->addWidget(title);
		outer->addWidget(CreateProfileBar(this));

		auto *top = new QHBoxLayout();
		auto *hint = new QLabel(T("Sleepy.Hint"), this);
		hint->setWordWrap(true);
		hint->setTextFormat(Qt::RichText);
		top->addWidget(hint, 1);
		openButton = new QPushButton(T("Sleepy.Open"), this);
		QPushButton *open = openButton;
		top->addWidget(open, 0, Qt::AlignTop);
		outer->addLayout(top);
		/* Streamer.bot connected: it delivers chat and events, SleepyChat rests */
		sbBanner = new QLabel(T("Sleepy.SbActive"), this);
		sbBanner->setWordWrap(true);
		sbBanner->setStyleSheet(
			QStringLiteral("QLabel { background: rgba(255,159,64,0.15); border: 1px solid #ff9f40;"
				       " border-radius: 4px; padding: 6px; }"));
		outer->addWidget(sbBanner);
		/* One button opens and closes it */
		auto updateOpen = [open]() {
			open->setText(T(SleepyChatWindowOpen() ? "Sleepy.Close" : "Sleepy.Open"));
		};
		updateOpen();
		connect(open, &QPushButton::clicked, this, [this, updateOpen]() {
			if (QWidget *dock = ToggleSleepyChatWindow(window()))
				connect(dock, &QObject::destroyed, this, updateOpen);
			updateOpen();
		});

		scroll = new QScrollArea(this);
		scroll->setWidgetResizable(true);
		scroll->setFrameShape(QFrame::NoFrame);
		outer->addWidget(scroll, 1);

		auto *bottom = new QHBoxLayout();
		auto *show = showCheck = new QCheckBox(T("Sleepy.ShowLinks"), this);
		auto *add = addButton = new QPushButton(T("Sleepy.Add"), this);
		auto *apply = applyButton = new QPushButton(T("MultiChat.Apply"), this);
		bottom->addWidget(show);
		bottom->addStretch(1);
		bottom->addWidget(add);
		bottom->addWidget(apply);
		outer->addLayout(bottom);

		connect(show, &QCheckBox::toggled, this, [this](bool on) {
			showLinks = on;
			for (const Row &r : rows)
				r.url->setEchoMode(on ? QLineEdit::Normal : QLineEdit::Password);
		});
		connect(apply, &QPushButton::clicked, this, [this]() { Save(Collect()); });
		auto *menu = new QMenu(add);
		int count = 0;
		const Platform *platforms = Platforms(count);
		for (int i = 0; i < count; i++) {
			const QString pid = QString::fromLatin1(platforms[i].id);
			menu->addAction(PluginIcon(platforms[i].icon), PlatformName(platforms[i]), this,
					[this, pid]() { Add(pid); });
		}
		add->setMenu(menu);
		/* Saved here or another profile: show what is stored */
		connect(AccountManager::Instance(), &AccountManager::MultiChatChanged, this, [this]() { Rebuild(); });
		connect(AccountManager::Instance(), &AccountManager::StreamerBotChanged, this,
			[this]() { UpdateSb(); });
		Rebuild();
		UpdateSb();
	}

	void UpdateSb()
	{
		const bool sb = StreamerBot::Instance()->Active();
		sbBanner->setVisible(sb);
		for (QWidget *w : {(QWidget *)scroll, (QWidget *)openButton, (QWidget *)showCheck, (QWidget *)addButton,
				   (QWidget *)applyButton})
			w->setEnabled(!sb);
	}

protected:
	/* The dock may have been closed with its own X meanwhile */
	void showEvent(QShowEvent *event) override
	{
		QWidget::showEvent(event);
		openButton->setText(T(SleepyChatWindowOpen() ? "Sleepy.Close" : "Sleepy.Open"));
	}

private:
	struct Row {
		QString id;
		QString platform;
		QLineEdit *name = nullptr;
		QLineEdit *url = nullptr;
		QCheckBox *source = nullptr;
		QCheckBox *dock = nullptr;
	};

	QLineEdit *UrlEdit(const QString &text, QWidget *parent)
	{
		auto *edit = new QLineEdit(text, parent);
		edit->setEchoMode(showLinks ? QLineEdit::Normal : QLineEdit::Password);
		edit->setPlaceholderText(QStringLiteral("https://sleepychat.org/chat/…"));
		connect(edit, &QLineEdit::returnPressed, this, [this]() { Save(Collect()); });
		return edit;
	}

	struct Platform {
		const char *id;
		const char *name;
		const char *icon;
	};
	static const Platform *Platforms(int &count)
	{
		static const Platform list[] = {{"combined", "Sleepy.Combined", "icons/plat-combined.svg"},
						{"twitch", "Twitch", "icons/plat-twitch.svg"},
						{"kick", "Kick", "icons/plat-kick.svg"},
						{"youtube", "YouTube", "icons/plat-youtube.svg"},
						{"tiktok", "TikTok", "icons/plat-tiktok.svg"}};
		count = 5;
		return list;
	}
	static QString PlatformName(const Platform &p)
	{
		return QString::fromLatin1(p.id) == QStringLiteral("combined") ? T(p.name)
									       : QString::fromLatin1(p.name);
	}

	/* A feed the user added: name, link, source and dock, delete */
	void AddOwnRow(const FeedEntry &f, QWidget *parent, QVBoxLayout *into)
	{
		auto *box = new QGroupBox(parent);
		auto *g = new QGridLayout(box);
		Row r;
		r.id = f.id;
		r.platform = f.platform;
		r.name = new QLineEdit(f.name, box);
		r.url = UrlEdit(f.url, box);
		r.source = new QCheckBox(T("Sleepy.AsSource"), box);
		r.source->setChecked(f.source);
		r.dock = new QCheckBox(T("Sleepy.AsDock"), box);
		r.dock->setChecked(f.dock);
		auto *remove = new QPushButton(T("Delete"), box);
		g->addWidget(new QLabel(T("Sleepy.Name"), box), 0, 0);
		g->addWidget(r.name, 0, 1, 1, 3);
		g->addWidget(new QLabel(T("Sleepy.Link"), box), 1, 0);
		g->addWidget(r.url, 1, 1, 1, 3);
		g->addWidget(r.source, 2, 1);
		g->addWidget(r.dock, 2, 2);
		g->addWidget(remove, 2, 3, Qt::AlignRight);
		g->setColumnStretch(2, 1);
		const QString id = f.id;
		connect(remove, &QPushButton::clicked, this, [this, id, box]() { Remove(id, box); });
		connect(r.name, &QLineEdit::returnPressed, this, [this]() { Save(Collect()); });
		rows.append(r);
		into->addWidget(box);
	}

	void Rebuild()
	{
		rows.clear();
		auto *inner = new QWidget();
		auto *layout = new QVBoxLayout(inner);
		layout->setContentsMargins(0, 0, 6, 0);
		const QList<FeedEntry> feeds = AccountManager::Instance()->Feeds();

		auto *ownInfo = new QLabel(T("Sleepy.OwnInfo"), inner);
		ownInfo->setWordWrap(true);
		ownInfo->setTextFormat(Qt::RichText);
		ownInfo->setStyleSheet(QStringLiteral("color:#999"));
		layout->addWidget(ownInfo);

		int count = 0;
		const Platform *platforms = Platforms(count);
		for (int i = 0; i < count; i++) {
			const Platform &p = platforms[i];
			const QString pid = QString::fromLatin1(p.id);
			int feedCount = 0;
			for (const FeedEntry &f : feeds)
				if (f.platform == pid && f.id != FeedCombined && f.id != FeedActivity)
					feedCount++;

			/* Frame with a header that folds the content in and out */
			auto *frame = new QFrame(inner);
			frame->setFrameShape(QFrame::StyledPanel);
			auto *v = new QVBoxLayout(frame);
			v->setContentsMargins(6, 4, 6, 6);
			auto *header = new QHBoxLayout();
			auto *arrow = new QToolButton(frame);
			arrow->setAutoRaise(true);
			auto *title = new QToolButton(frame);
			title->setAutoRaise(true);
			title->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
			title->setIcon(PluginIcon(p.icon));
			title->setIconSize(QSize(20, 20));
			QString text = PlatformName(p);
			if (feedCount > 0)
				text += QStringLiteral("  (%1)").arg(feedCount);
			title->setText(text);
			QFont bold = title->font();
			bold.setBold(true);
			title->setFont(bold);
			auto *add = new QPushButton(T("Sleepy.AddHere"), frame);
			header->addWidget(arrow);
			header->addWidget(title);
			header->addStretch(1);
			header->addWidget(add);
			v->addLayout(header);

			auto *content = new QWidget(frame);
			auto *cv = new QVBoxLayout(content);
			cv->setContentsMargins(0, 0, 0, 0);
			v->addWidget(content);

			if (pid == QStringLiteral("combined")) {
				auto *fixedBox = new QWidget(content);
				auto *grid = new QGridLayout(fixedBox);
				grid->setContentsMargins(0, 0, 0, 0);
				int line = 0;
				for (const FeedEntry &f : feeds) {
					if (f.id != FeedCombined && f.id != FeedActivity)
						continue;
					Row r;
					r.id = f.id;
					r.platform = f.platform;
					r.url = UrlEdit(f.url, fixedBox);
					r.source = new QCheckBox(T("Sleepy.AsSource"), fixedBox);
					r.source->setChecked(f.source);
					grid->addWidget(new QLabel(T(f.id == FeedCombined ? "MultiChat.ChatLink"
											  : "MultiChat.ActivityLink"),
								   fixedBox),
							line, 0);
					grid->addWidget(r.url, line, 1);
					grid->addWidget(r.source, line, 2);
					line++;
					rows.append(r);
				}
				auto *info = new QLabel(T("Sleepy.CombinedInfo"), fixedBox);
				info->setWordWrap(true);
				info->setStyleSheet(QStringLiteral("color:#999"));
				grid->addWidget(info, line, 0, 1, 3);
				grid->setColumnStretch(1, 1);
				cv->addWidget(fixedBox);
			}
			for (const FeedEntry &f : feeds)
				if (f.platform == pid && f.id != FeedCombined && f.id != FeedActivity)
					AddOwnRow(f, content, cv);
			if (feedCount == 0 && pid != QStringLiteral("combined")) {
				auto *none = new QLabel(T("Sleepy.NoFeeds"), content);
				none->setStyleSheet(QStringLiteral("color:#999"));
				cv->addWidget(none);
			}

			const bool open = expanded.contains(pid);
			content->setVisible(open);
			arrow->setArrowType(open ? Qt::DownArrow : Qt::RightArrow);
			auto toggle = [this, pid, content, arrow]() {
				const bool on = !content->isVisible();
				content->setVisible(on);
				arrow->setArrowType(on ? Qt::DownArrow : Qt::RightArrow);
				if (on)
					expanded.insert(pid);
				else
					expanded.remove(pid);
			};
			connect(arrow, &QToolButton::clicked, this, toggle);
			connect(title, &QToolButton::clicked, this, toggle);
			connect(add, &QPushButton::clicked, this, [this, pid]() { Add(pid); });
			layout->addWidget(frame);
		}
		layout->addStretch(1);
		scroll->setWidget(inner);
	}

	QList<FeedEntry> Collect() const
	{
		QList<FeedEntry> list;
		for (const Row &r : rows) {
			FeedEntry f;
			f.id = r.id;
			f.platform = r.platform;
			f.name = r.name ? r.name->text().trimmed() : QString();
			f.url = r.url->text().trimmed();
			f.source = r.source->isChecked();
			f.dock = r.dock ? r.dock->isChecked() : true;
			list.append(f);
		}
		return list;
	}

	bool Save(const QList<FeedEntry> &list)
	{
		for (int i = 0; i < list.size(); i++) {
			const QString &url = list[i].url;
			if (!url.isEmpty() && !url.startsWith(QStringLiteral("https://"), Qt::CaseInsensitive) &&
			    !url.startsWith(QStringLiteral("http://"), Qt::CaseInsensitive)) {
				QMessageBox::warning(this, T("Settings.SleepyChat"), T("MultiChat.BadUrl"));
				if (i < rows.size())
					rows[i].url->setFocus();
				return false;
			}
		}
		AccountManager::Instance()->SetFeeds(list);
		return true;
	}

	void Add(const QString &platform)
	{
		QList<FeedEntry> list = Collect();
		int count = 0, inPlatform = 0;
		const Platform *platforms = Platforms(count);
		QString base;
		for (int i = 0; i < count; i++)
			if (platform == QString::fromLatin1(platforms[i].id))
				base = PlatformName(platforms[i]);
		for (const FeedEntry &e : list)
			if (e.platform == platform && e.id != FeedCombined && e.id != FeedActivity)
				inPlatform++;
		FeedEntry f;
		f.id = QUuid::createUuid().toString(QUuid::WithoutBraces).left(8);
		f.platform = platform;
		f.name = QStringLiteral("%1 %2").arg(base).arg(inPlatform + 1);
		list.append(f);
		expanded.insert(platform);
		if (!Save(list))
			return;
		/* Let the name of the new feed be typed */
		const QString id = f.id;
		QTimer::singleShot(0, this, [this, id]() {
			for (const Row &r : rows) {
				if (r.id == id && r.name) {
					scroll->ensureWidgetVisible(r.name->parentWidget());
					r.name->setFocus();
					r.name->selectAll();
				}
			}
		});
	}

	void Remove(const QString &id, QWidget *box)
	{
		QString name;
		for (const Row &r : rows)
			if (r.id == id && r.name)
				name = r.name->text();
		if (!AskYesNo(box, T("Settings.SleepyChat"), T("Sleepy.DeleteText").arg(name)))
			return;
		QList<FeedEntry> list = Collect();
		for (int i = 0; i < list.size(); i++)
			if (list[i].id == id)
				list.removeAt(i--);
		Save(list);
	}

	QScrollArea *scroll;
	QPushButton *openButton;
	QLabel *sbBanner;
	QCheckBox *showCheck;
	QPushButton *addButton;
	QPushButton *applyButton;
	QList<Row> rows;
	bool showLinks = false;
	/* Frames that are unfolded; the combined one at first */
	QSet<QString> expanded = {QStringLiteral("combined")};
};

} // namespace

QWidget *CreateSleepyChatPage(QWidget *parent, QLabel *title)
{
	return new SleepyChatPage(parent, title);
}
