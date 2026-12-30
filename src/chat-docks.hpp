/*
DragonCast - multistreaming plugin for OBS Studio
Copyright (C) 2026 RedDragonNode

This program is free software; you can redistribute it and/or modify
it under the terms of the GNU General Public License as published by
the Free Software Foundation; either version 2 of the License, or
(at your option) any later version.
*/

#pragma once

#include "chat-hub.hpp"

#include <QHash>
#include <QPointer>
#include <QWidget>

#include <functional>

class QComboBox;
class QDockWidget;
class QSplitter;
class QLabel;
class QLineEdit;
class QPushButton;
class QTabWidget;
class QTextBrowser;
class QVBoxLayout;
class QCefWidget;

/* SleepyChat's own site in a window of its own (not listed under Docks),
 * signed in with the same cookies as the chat docks */
void OpenSleepyChatWindow(QWidget *parent);
/* Opens it, or closes it when it is open; returns the dock while it is open */
QWidget *ToggleSleepyChatWindow(QWidget *parent);
bool SleepyChatWindowOpen();
void CloseSleepyChatWindow();
/* After a profile switch: the window shows the new profile's sign-in */
void SleepyChatProfileChanged();

/* YouTube Studio as a dock, for what Streamer.bot cannot change. Signed in per OBS
 * profile; the browser runs only while the dock is open */
QWidget *CreateYouTubeStudioDock(QWidget *parent);
/* Shows the dock with the stream that waits or runs, otherwise the live control room */
void OpenYouTubeStudioDock();
void YouTubeStudioProfileChanged();
/* Before OBS shuts the browser down */
void CloseYouTubeStudio();

/* Hint shown while no account is connected, with a button to the settings */
QWidget *CreateNoAccountHint(QWidget *parent, std::function<void()> openSettings,
			     const char *textKey = "Chat.NoAccount");

class PopoutChat;

/* Follows, subs, gifts, raids, bits, Super Chats, …: the activity link's
 * page if one is set, otherwise the events of the connected accounts */
class ActivityDock : public QWidget {
	Q_OBJECT

public:
	ActivityDock(std::function<void()> openSettings, QWidget *parent = nullptr);
	/* Before OBS shuts the browser down */
	void CloseBrowser();

private:
	void Append(const ActivityEvent &event);
	void UpdateState();

	QTextBrowser *log;
	QWidget *hint;
	PopoutChat *web;
};

class StreamInfoRow;

/* Title, category and viewers of each connected platform */
class StreamInfoDock : public QWidget {
	Q_OBJECT

public:
	StreamInfoDock(std::function<void()> openSettings, QWidget *parent = nullptr);

private:
	void Rebuild();

	QWidget *hint;
	QWidget *content;
	QVBoxLayout *rows;
	/* YouTube has a part of its own below, with its state on top */
	QVBoxLayout *youtubeRows;
	QHash<QString, StreamInfoRow *> rowByKey;
};

/* A chat web page in a dock: the multi-chat link (or a platform's own
 * pop-out chat page, Twitch or Kick) */
class PopoutChat : public QWidget {
	Q_OBJECT

public:
	/* Shows the SleepyChat feed with this id (see FeedEntry) */
	PopoutChat(const QString &feedId, std::function<void()> openSettings, QWidget *parent = nullptr);
	/* Before OBS shuts the browser down */
	void CloseBrowser();

protected:
	void showEvent(QShowEvent *event) override;

private:
	QString Url() const;
	void UpdatePage();

	QString feedId;
	QVBoxLayout *layout;
	QWidget *hint;
	QLabel *message;
	QPushButton *external;
	QPointer<QCefWidget> browser;
	/* Multi-chat only: the chat from Streamer.bot when no link is set */
	QWidget *hubChat = nullptr;
	QString loadedUrl;
	bool closed = false;
};
