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
#include <QJsonArray>
#include <QJsonObject>
#include <QObject>
#include <QSet>
#include <QString>
#include <QTimer>

class WebSocketClient;

/* Client of Streamer.bot's WebSocket server. Chat, events and viewers of
 * Twitch, YouTube and Kick come from the accounts signed in to Streamer.bot,
 * so DragonCast needs no sign-in or developer app of its own. */
class StreamerBot : public QObject {
	Q_OBJECT

public:
	static StreamerBot *Instance();

	void Start();
	void Stop();

	/* Switched on for this profile */
	bool Active() const;
	/* Connected (and signed in, if the server wants a password) */
	bool Ready() const { return ready; }
	QString Status() const { return status; }
	/* Streamer.bot delivers this platform */
	bool Covers(int platform) const;
	/* Sending needs the WebSocket password (Streamer.bot's rule) */
	bool CanSend(int platform) const;
	void Send(int platform, const QString &text);

	QList<StreamInfoEntry> Entries() const;

	/* The YouTube stream that waits or runs (empty: none known). Never a finished
	 * one: a change for it would rewrite the finished video */
	QString OpenBroadcast() const { return openBroadcast; }
	/* A stream that still waits, to be kept over a restart: Streamer.bot reports it
	 * only when something changes. {id, title, categoryId}, empty when there is none */
	QJsonObject WaitingBroadcast() const { return waitingBroadcast; }
	void SetWaitingBroadcast(const QJsonObject &broadcast) { waitingBroadcast = broadcast; }

	/* Title and category: set by the action "DragonCast Stream-Info", which the
	 * user imports into Streamer.bot (data/streamerbot/DragonCast-StreamInfo.txt) */
	struct InfoChange {
		QString title;
		QString category;
		QString youtubeCategory;
		bool platforms[PlatformCount] = {};
		/* Empty: title / category above */
		QString ownTitle[PlatformCount];
		QString ownCategory[PlatformCount];
		/* Twitch category id from a search: sets exactly that one (empty: by name) */
		QString twitchCategoryId;
		/* YouTube only, empty: unchanged */
		QString youtubeDescription;
		/* "public", "unlisted" or "private" (empty: unchanged), and the
		 * broadcast it is for (empty: OpenBroadcast, otherwise the latest one
		 * Streamer.bot monitors) */
		QString youtubePrivacy;
		QString youtubeId;
	};
	enum ActionState { ActionUnknown, ActionMissing, ActionInstalled };
	ActionState Action() const { return action; }
	/* Version the imported action reports (0: not known yet, 1: first one) */
	int ActionVersion() const { return actionVersion; }
	/* The version in data/streamerbot: older ones should be imported again */
	static int LatestActionVersion();
	/* Twitch category search through the action (needs version 2) */
	bool CanSearch() const;
	/* Description and visibility of a YouTube stream (action version 3) */
	bool CanEditYouTube() const;
	/* Returns the request id of the answer (CategoriesFound), or empty */
	QString SearchCategories(const QString &query);
	/* Asks Streamer.bot again whether the action is there */
	void CheckAction();
	/* Returns the request id that comes back with the result, or empty */
	QString ChangeInfo(const InfoChange &change);

signals:
	void StatusChanged();
	void ActionChanged();
	/* results: platform key ("twitch", "kick", "youtube") -> {title, category,
	 * description, privacy, name, error} */
	void InfoChangeResult(const QString &requestId, const QJsonObject &results);
	void InfoChangeFailed(const QString &requestId, const QString &error);
	/* results: [{id, name, boxArt}]; error empty, "notwitch" or a message */
	void CategoriesFound(const QString &requestId, const QString &query, const QJsonArray &results,
			     const QString &error);
	/* A YouTube broadcast was reported (new, changed, started); privacy may be empty */
	void BroadcastReported(const QString &id, const QString &privacy, const QString &status);

private:
	StreamerBot() = default;

	void Reconnect();
	void SetStatus(const QString &text);
	void OnText(const QByteArray &text);
	void OnHello(const QJsonObject &hello);
	void OnResponse(const QJsonObject &response);
	void OnEvent(const QString &source, const QString &type, const QJsonObject &data);
	void Subscribe();
	QString Request(const QString &name, QJsonObject body);
	void MarkSeen(int platform);
	void OnCustom(const QJsonObject &data);
	/* Takes over what a YouTube broadcast event says; false without a broadcast id */
	bool SetBroadcast(const QJsonObject &data);
	void SetAction(ActionState state);
	void AskActionVersion();
	/* DoAction of the DragonCast Stream-Info action; returns the request id */
	QString CallAction(QJsonObject args);

	WebSocketClient *socket = nullptr;
	QTimer retry;
	bool started = false;
	bool ready = false;
	bool authenticated = false;
	QString status;
	QString version;
	int nextId = 0;
	QHash<QString, QString> pending;
	bool seen[PlatformCount] = {};
	StreamInfoEntry info[PlatformCount];
	QString openBroadcast;
	QJsonObject waitingBroadcast;
	/* Event types whose fields were not understood: logged once */
	QSet<QString> logged;
	ActionState action = ActionUnknown;
	/* Info changes waiting for the action's answer, by request id */
	QHash<QString, InfoChange> changes;
	int actionVersion = 0;
	QString versionRequest;
	QSet<QString> searches;
};
