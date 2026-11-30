/*
DragonCast - multistreaming plugin for OBS Studio
Copyright (C) 2026 RedDragonNode

This program is free software; you can redistribute it and/or modify
it under the terms of the GNU General Public License as published by
the Free Software Foundation; either version 2 of the License, or
(at your option) any later version.
*/

#include "chat-hub.hpp"
#include "streamerbot.hpp"

#include <obs-module.h>

static constexpr int MaxHistory = 300;

static QString T(const char *key)
{
	return QString::fromUtf8(obs_module_text(key));
}

ChatHub *ChatHub::Instance()
{
	static ChatHub *instance = new ChatHub();
	return instance;
}

void ChatHub::SendChat(int platform, const QString &text)
{
	if (text.trimmed().isEmpty())
		return;
	StreamerBot *sb = StreamerBot::Instance();
	for (int p = 0; p < PlatformCount; p++) {
		if (platform >= 0 && p != platform)
			continue;
		if (sb->CanSend(p))
			sb->Send(p, text);
		/* Sending to all: only where it can go; not signed in there is no error */
		else if (platform >= 0 || sb->Covers(p))
			emit SendFailed(p, sb->Covers(p) ? T("Sb.SendNeedsPassword") : T("Chat.NotConnected"));
	}
}

QList<StreamInfoEntry> ChatHub::Info() const
{
	return StreamerBot::Instance()->Entries();
}

void ChatHub::AddMessage(const ChatMessage &message)
{
	history.append(message);
	while (history.size() > MaxHistory)
		history.removeFirst();
	emit MessageReceived(message);
}

void ChatHub::AddActivity(const ActivityEvent &event)
{
	activities.append(event);
	while (activities.size() > MaxHistory)
		activities.removeFirst();
	emit ActivityReceived(event);
}
