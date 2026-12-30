/*
DragonCast - multistreaming plugin for OBS Studio
Copyright (C) 2026 RedDragonNode

This program is free software; you can redistribute it and/or modify
it under the terms of the GNU General Public License as published by
the Free Software Foundation; either version 2 of the License, or
(at your option) any later version.
*/

#pragma once

#include "accounts.hpp"

#include <QDateTime>
#include <QList>
#include <QObject>
#include <QString>

/* A badge (broadcaster, moderator, sub, …) or an emote: name and image link */
struct ChatImage {
	QString name;
	QString url;
};

struct ChatMessage {
	int platform = 0;
	QString author;
	QString color;
	QString text;
	QDateTime time;
	bool owner = false;
	bool moderator = false;
	bool member = false;
	/* Paid message (Super Chat, cheer): shown highlighted */
	QString highlight;
	/* Which stream it came from when there are several (YouTube) */
	QString source;
	QList<ChatImage> badges;
	/* Emotes by the word that stands for them in the text */
	QList<ChatImage> emotes;
};

struct ActivityEvent {
	int platform = 0;
	/* follow, sub, gift, resub, cheer, raid, redeem, superchat, sticker, member, milestone */
	QString type;
	QString user;
	QString detail;
	QDateTime time;
};

struct StreamInfoEntry {
	int platform = 0;
	/* YouTube: broadcast id; others: empty */
	QString key;
	QString label;
	bool live = false;
	int viewers = -1;
	QString title;
	QString categoryId;
	QString categoryName;
	/* YouTube only */
	QString description;
	/* YouTube: "public", "unlisted" or "private"; empty: not known */
	QString privacy;
};

/* Chat, activity and stream info, all from Streamer.bot: kept here so the
 * docks show what came before they were opened */
class ChatHub : public QObject {
	Q_OBJECT

public:
	static ChatHub *Instance();

	/* platform -1: every platform that can send */
	void SendChat(int platform, const QString &text);
	QList<StreamInfoEntry> Info() const;

	QList<ChatMessage> History() const { return history; }
	QList<ActivityEvent> Activities() const { return activities; }

	/* For the Streamer.bot client */
	void AddMessage(const ChatMessage &message);
	void AddActivity(const ActivityEvent &event);
	void NotifyInfo() { emit InfoChanged(); }

signals:
	void MessageReceived(const ChatMessage &message);
	void ActivityReceived(const ActivityEvent &event);
	void InfoChanged();
	void SendFailed(int platform, const QString &error);

private:
	ChatHub() = default;

	QList<ChatMessage> history;
	QList<ActivityEvent> activities;
};
