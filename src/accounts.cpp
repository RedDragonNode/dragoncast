/*
DragonCast - multistreaming plugin for OBS Studio
Copyright (C) 2026 RedDragonNode

This program is free software; you can redistribute it and/or modify
it under the terms of the GNU General Public License as published by
the Free Software Foundation; either version 2 of the License, or
(at your option) any later version.
*/

#include "accounts.hpp"

#include <obs-module.h>
#include <obs-frontend-api.h>

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>

#ifdef _WIN32
#define NOMINMAX
#include <windows.h>
#include <dpapi.h>
#endif

/* ---- Encryption for the current Windows user ---------------------------- */

static const char kEntropy[] = "DragonCast accounts";

static QString Protect(const QString &plain)
{
	if (plain.isEmpty())
		return QString();
#ifdef _WIN32
	const QByteArray in = plain.toUtf8();
	DATA_BLOB input{(DWORD)in.size(), (BYTE *)in.constData()};
	DATA_BLOB entropy{(DWORD)sizeof(kEntropy), (BYTE *)kEntropy};
	DATA_BLOB output{};
	if (!CryptProtectData(&input, L"DragonCast", &entropy, nullptr, nullptr, CRYPTPROTECT_UI_FORBIDDEN, &output))
		return QString();
	const QByteArray result((const char *)output.pbData, (qsizetype)output.cbData);
	LocalFree(output.pbData);
	return QString::fromLatin1(result.toBase64());
#else
	return QString::fromLatin1(plain.toUtf8().toBase64());
#endif
}

static QString Unprotect(const QString &stored)
{
	if (stored.isEmpty())
		return QString();
	const QByteArray in = QByteArray::fromBase64(stored.toLatin1());
#ifdef _WIN32
	DATA_BLOB input{(DWORD)in.size(), (BYTE *)in.constData()};
	DATA_BLOB entropy{(DWORD)sizeof(kEntropy), (BYTE *)kEntropy};
	DATA_BLOB output{};
	if (!CryptUnprotectData(&input, nullptr, &entropy, nullptr, nullptr, CRYPTPROTECT_UI_FORBIDDEN, &output))
		return QString();
	const QString result = QString::fromUtf8((const char *)output.pbData, (qsizetype)output.cbData);
	LocalFree(output.pbData);
	return result;
#else
	return QString::fromUtf8(in);
#endif
}

QString AccountManager::Name(int platform)
{
	switch (platform) {
	case PlatformTwitch:
		return QStringLiteral("Twitch");
	case PlatformYouTube:
		return QStringLiteral("YouTube");
	case PlatformKick:
		return QStringLiteral("Kick");
	}
	return QString();
}

QColor AccountManager::Color(int platform)
{
	switch (platform) {
	case PlatformTwitch:
		return QColor(0x91, 0x46, 0xff);
	case PlatformYouTube:
		return QColor(0xff, 0x30, 0x30);
	case PlatformKick:
		return QColor(0x53, 0xfc, 0x18);
	}
	return QColor(Qt::gray);
}

AccountManager *AccountManager::Instance()
{
	static AccountManager *instance = new AccountManager();
	return instance;
}

/* The two fixed feeds first, then the user's own */
static void EnsureFixedFeeds(QList<FeedEntry> &list)
{
	const QString fixed[2] = {FeedCombined, FeedActivity};
	for (int i = 1; i >= 0; i--) {
		int at = -1;
		for (int j = 0; j < list.size(); j++)
			if (list[j].id == fixed[i])
				at = j;
		FeedEntry entry;
		if (at >= 0)
			entry = list.takeAt(at);
		entry.id = fixed[i];
		entry.platform = QStringLiteral("combined");
		entry.dock = true;
		list.prepend(entry);
	}
}

QString AccountManager::FeedUrl(const QString &id) const
{
	for (const FeedEntry &f : feeds)
		if (f.id == id)
			return f.url;
	return QString();
}

void AccountManager::SetFeeds(const QList<FeedEntry> &list)
{
	QList<FeedEntry> next = list;
	EnsureFixedFeeds(next);
	for (FeedEntry &f : next)
		f.url = f.url.trimmed();
	feeds = next;
	Save();
	emit MultiChatChanged();
}

void AccountManager::SetStreamerBot(const StreamerBotSettings &settings)
{
	StreamerBotSettings next = settings;
	next.host = next.host.trimmed();
	if (next.host.isEmpty())
		next.host = QStringLiteral("127.0.0.1");
	next.endpoint = next.endpoint.trimmed();
	if (!next.endpoint.startsWith(QLatin1Char('/')))
		next.endpoint.prepend(QLatin1Char('/'));
	streamerBot = next;
	Save();
	emit StreamerBotChanged();
}

static QString ProfileFile()
{
	char *dir = obs_frontend_get_current_profile_path();
	const QString path = dir ? QDir(QString::fromUtf8(dir)).filePath(QStringLiteral("dragoncast-accounts.json"))
				 : QString();
	bfree(dir);
	return path;
}

static QJsonObject ReadJson(const QString &path)
{
	QFile file(path);
	if (path.isEmpty() || !file.open(QIODevice::ReadOnly))
		return QJsonObject();
	return QJsonDocument::fromJson(file.readAll()).object();
}

static void WriteJson(const QString &path, const QJsonObject &root)
{
	if (path.isEmpty())
		return;
	QDir().mkpath(QFileInfo(path).absolutePath());
	QFile file(path);
	if (file.open(QIODevice::WriteOnly | QIODevice::Truncate))
		file.write(QJsonDocument(root).toJson());
}

void AccountManager::Load()
{
	/* Earlier versions signed in with developer apps of their own: those
	 * settings (and their encrypted tokens) are no longer used */
	char *old = obs_module_config_path("accounts.json");
	if (old)
		QFile::remove(QString::fromUtf8(old));
	bfree(old);
	LoadProfile();
}

void AccountManager::LoadProfile()
{
	profileFile = ProfileFile();
	const QJsonObject root = ReadJson(profileFile);
	feeds.clear();
	if (root.contains(QStringLiteral("feeds"))) {
		for (const QJsonValue &v : root.value(QStringLiteral("feeds")).toArray()) {
			const QJsonObject o = v.toObject();
			FeedEntry f;
			f.id = o.value(QStringLiteral("id")).toString();
			f.name = o.value(QStringLiteral("name")).toString();
			f.url = Unprotect(o.value(QStringLiteral("url")).toString());
			f.source = o.value(QStringLiteral("source")).toBool(true);
			f.dock = o.value(QStringLiteral("dock")).toBool(true);
			f.platform = o.value(QStringLiteral("platform")).toString(QStringLiteral("combined"));
			if (!f.id.isEmpty())
				feeds.append(f);
		}
	} else {
		/* Earlier versions: fixed links per platform */
		const struct {
			const char *key;
			const char *id;
			const char *name;
		} old[] = {{"multichat_url", "combined", ""},      {"activity_url", "activity", ""},
			   {"feed_twitch", "twitch", "Twitch"},    {"feed_kick", "kick", "Kick"},
			   {"feed_youtube", "youtube", "YouTube"}, {"feed_tiktok", "tiktok", "TikTok"}};
		for (const auto &o : old) {
			FeedEntry f;
			f.id = QString::fromLatin1(o.id);
			f.name = QString::fromLatin1(o.name);
			f.url = Unprotect(root.value(QString::fromLatin1(o.key)).toString());
			f.dock = !f.url.isEmpty();
			f.platform = f.name.isEmpty() ? QStringLiteral("combined") : f.id;
			if (!f.url.isEmpty() || f.name.isEmpty())
				feeds.append(f);
		}
	}
	EnsureFixedFeeds(feeds);

	const QJsonObject sb = root.value(QStringLiteral("streamerbot")).toObject();
	streamerBot = StreamerBotSettings();
	streamerBot.enabled = sb.value(QStringLiteral("enabled")).toBool(false);
	streamerBot.host = sb.value(QStringLiteral("host")).toString(streamerBot.host);
	streamerBot.port = sb.value(QStringLiteral("port")).toInt(streamerBot.port);
	streamerBot.endpoint = sb.value(QStringLiteral("endpoint")).toString(streamerBot.endpoint);
	streamerBot.password = Unprotect(sb.value(QStringLiteral("password")).toString());

	/* Sign-ins of earlier versions: removed from the profile */
	if (root.contains(QStringLiteral("twitch")) || root.contains(QStringLiteral("youtube")) ||
	    root.contains(QStringLiteral("kick")))
		Save();
}

void AccountManager::OnProfileChanged()
{
	if (ProfileFile() == profileFile)
		return;
	LoadProfile();
	emit MultiChatChanged();
	emit StreamerBotChanged();
}

void AccountManager::Save()
{
	QJsonObject profile;
	QJsonArray feedArray;
	for (const FeedEntry &f : feeds)
		feedArray.append(QJsonObject{{QStringLiteral("id"), f.id},
					     {QStringLiteral("name"), f.name},
					     {QStringLiteral("url"), Protect(f.url)},
					     {QStringLiteral("source"), f.source},
					     {QStringLiteral("dock"), f.dock},
					     {QStringLiteral("platform"), f.platform}});
	profile.insert(QStringLiteral("feeds"), feedArray);
	profile.insert(QStringLiteral("streamerbot"),
		       QJsonObject{{QStringLiteral("enabled"), streamerBot.enabled},
				   {QStringLiteral("host"), streamerBot.host},
				   {QStringLiteral("port"), streamerBot.port},
				   {QStringLiteral("endpoint"), streamerBot.endpoint},
				   {QStringLiteral("password"), Protect(streamerBot.password)}});
	/* Into the file the settings were read from, not a profile switched to since */
	WriteJson(profileFile, profile);
}
