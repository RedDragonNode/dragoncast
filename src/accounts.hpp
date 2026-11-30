/*
DragonCast - multistreaming plugin for OBS Studio
Copyright (C) 2026 RedDragonNode

This program is free software; you can redistribute it and/or modify
it under the terms of the GNU General Public License as published by
the Free Software Foundation; either version 2 of the License, or
(at your option) any later version.
*/

#pragma once

#include <QColor>
#include <QJsonObject>
#include <QList>
#include <QObject>
#include <QString>
#include <QStringList>

enum Platform { PlatformTwitch = 0, PlatformYouTube = 1, PlatformKick = 2, PlatformCount = 3 };

/* A SleepyChat feed link. "combined" (the "DragonCast Multi-Chat" dock)
 * and "activity" (the "DragonCast Activity" dock) always exist; the user
 * adds and names any others, each with a dock of its own if wanted. */
struct FeedEntry {
	QString id;
	QString name;
	QString url;
	/* Which frame of the SleepyChat page: "combined", "twitch", "kick",
	 * "youtube" or "tiktok" */
	QString platform = QStringLiteral("combined");
	/* Offered in the "DragonCast Chat" source */
	bool source = true;
	/* Listed under OBS' Docks (own feeds only) */
	bool dock = true;
};

inline const QString FeedCombined = QStringLiteral("combined");
inline const QString FeedActivity = QStringLiteral("activity");

/* Connection to a local Streamer.bot (its WebSocket server): chat, events
 * and viewers of the accounts signed in there, per OBS profile */
struct StreamerBotSettings {
	bool enabled = false;
	QString host = QStringLiteral("127.0.0.1");
	int port = 8080;
	QString endpoint = QStringLiteral("/");
	QString password;
};

/* DragonCast's settings that belong to the OBS profile: SleepyChat feed
 * links and the Streamer.bot connection. Kept in dragoncast-accounts.json
 * in the profile folder; links and password encrypted for the Windows user
 * (DPAPI). */
class AccountManager : public QObject {
	Q_OBJECT

public:
	static AccountManager *Instance();

	void Load();
	void Save();
	void OnProfileChanged();

	/* SleepyChat feed links, shown in DragonCast's chat docks; they carry
	 * an access token */
	QList<FeedEntry> Feeds() const { return feeds; }
	QString FeedUrl(const QString &id) const;
	void SetFeeds(const QList<FeedEntry> &list);
	StreamerBotSettings StreamerBot() const { return streamerBot; }
	void SetStreamerBot(const StreamerBotSettings &settings);

	static QString Name(int platform);
	static QColor Color(int platform);

signals:
	void MultiChatChanged();
	void StreamerBotChanged();

private:
	AccountManager() = default;
	void LoadProfile();

	QString profileFile;
	QList<FeedEntry> feeds;
	StreamerBotSettings streamerBot;
};
