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

signals:
	void StatusChanged();

private:
	StreamerBot() = default;

	void Reconnect();
	void SetStatus(const QString &text);
	void OnText(const QByteArray &text);
	void OnHello(const QJsonObject &hello);
	void OnResponse(const QJsonObject &response);
	void OnEvent(const QString &source, const QString &type, const QJsonObject &data);
	void Subscribe();
	void Request(const QString &name, QJsonObject body);
	void MarkSeen(int platform);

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
	/* Event types whose fields were not understood: logged once */
	QSet<QString> logged;
};
