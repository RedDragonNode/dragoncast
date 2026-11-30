/*
DragonCast - multistreaming plugin for OBS Studio
Copyright (C) 2026 RedDragonNode

This program is free software; you can redistribute it and/or modify
it under the terms of the GNU General Public License as published by
the Free Software Foundation; either version 2 of the License, or
(at your option) any later version.
*/

#include "chat-source.hpp"
#include "accounts.hpp"

#include <obs-module.h>

#include <QCoreApplication>
#include <QMetaObject>
#include <QString>
#include <QDir>
#include <QFileInfo>
#include <QUrl>
#include <QUrlQuery>
#include <QThread>

#include <mutex>
#include <set>

namespace {

struct ChatSource {
	obs_source_t *source = nullptr;
	obs_source_t *browser = nullptr;
	QString feed;
	int width = 400;
	int height = 600;
	QString css;
	/* Streamer.bot overlay */
	int fontSize = 20;
	int spacing = 4;
	int fade = 0;
	bool logo = true;
	bool badges = true;
};

/* "sb:all", "sb:twitch", …: Streamer.bot's chat drawn by DragonCast */
bool IsStreamerBotFeed(const QString &feed)
{
	return feed.startsWith(QLatin1String("sb:"));
}

std::mutex sourcesMutex;
std::set<ChatSource *> sources;

/* DragonCast's own overlay page with the profile's Streamer.bot connection
 * after "#": the address is never saved in the scene collection */
QString StreamerBotLink(const ChatSource *c)
{
	const StreamerBotSettings s = AccountManager::Instance()->StreamerBot();
	if (!s.enabled)
		return QString();
	char *file = obs_module_file("overlay/chat.html");
	/* OBS gives it relative to its program folder: the browser needs it whole */
	const QString path = file ? QFileInfo(QString::fromUtf8(file)).absoluteFilePath() : QString();
	bfree(file);
	if (path.isEmpty())
		return QString();
	const QString which = c->feed.mid(3);
	QUrlQuery q;
	q.addQueryItem(QStringLiteral("host"), s.host);
	q.addQueryItem(QStringLiteral("port"), QString::number(s.port));
	q.addQueryItem(QStringLiteral("endpoint"), s.endpoint);
	if (!s.password.isEmpty())
		q.addQueryItem(QStringLiteral("pw"), QString::fromLatin1(QUrl::toPercentEncoding(s.password)));
	q.addQueryItem(QStringLiteral("platforms"),
		       which == QLatin1String("all") ? QStringLiteral("twitch,youtube,kick") : which);
	q.addQueryItem(QStringLiteral("size"), QString::number(c->fontSize));
	q.addQueryItem(QStringLiteral("gap"), QString::number(c->spacing));
	q.addQueryItem(QStringLiteral("fade"), QString::number(c->fade));
	q.addQueryItem(QStringLiteral("logo"), c->logo ? QStringLiteral("1") : QStringLiteral("0"));
	q.addQueryItem(QStringLiteral("badges"), c->badges ? QStringLiteral("1") : QStringLiteral("0"));
	/* Loaded the way OBS' browser source loads a local file (a file:// link is refused) */
	return QStringLiteral("http://absolute/") +
	       QString::fromLatin1(QUrl::toPercentEncoding(QDir::fromNativeSeparators(path), "/:")) + QLatin1Char('#') +
	       q.toString(QUrl::FullyEncoded);
}

/* The link of a feed; read on the UI thread, where the settings live */
QString LinkOf(const ChatSource *c)
{
	QString url;
	auto read = [&]() {
		url = IsStreamerBotFeed(c->feed) ? StreamerBotLink(c) : AccountManager::Instance()->FeedUrl(c->feed);
	};
	if (!QCoreApplication::instance() || QThread::currentThread() == QCoreApplication::instance()->thread())
		read();
	else
		QMetaObject::invokeMethod(QCoreApplication::instance(), read, Qt::BlockingQueuedConnection);
	return url;
}

void Apply(ChatSource *c)
{
	obs_data_t *s = obs_data_create();
	const QString link = LinkOf(c);
	obs_data_set_string(s, "url", link.toUtf8().constData());
	obs_data_set_bool(s, "is_local_file", false);
	obs_data_set_int(s, "width", c->width);
	obs_data_set_int(s, "height", c->height);
	obs_data_set_string(s, "css", c->css.toUtf8().constData());
	obs_data_set_bool(s, "shutdown", false);
	obs_data_set_bool(s, "reroute_audio", false);
	if (!c->browser) {
		c->browser = obs_source_create_private("browser_source", "DragonCast Chat (browser)", s);
		if (c->browser)
			obs_source_add_active_child(c->source, c->browser);
	} else {
		obs_source_update(c->browser, s);
	}
	obs_data_release(s);
}

void Read(ChatSource *c, obs_data_t *settings)
{
	c->feed = QString::fromUtf8(obs_data_get_string(settings, "feed"));
	c->width = (int)obs_data_get_int(settings, "width");
	c->height = (int)obs_data_get_int(settings, "height");
	c->css = QString::fromUtf8(obs_data_get_string(settings, "css"));
	c->fontSize = (int)obs_data_get_int(settings, "sb_size");
	c->spacing = (int)obs_data_get_int(settings, "sb_gap");
	c->fade = (int)obs_data_get_int(settings, "sb_fade");
	c->logo = obs_data_get_bool(settings, "sb_logo");
	c->badges = obs_data_get_bool(settings, "sb_badges");
}

const char *GetName(void *)
{
	return obs_module_text("ChatSource.Name");
}

void *Create(obs_data_t *settings, obs_source_t *source)
{
	auto *c = new ChatSource();
	c->source = source;
	Read(c, settings);
	Apply(c);
	std::lock_guard<std::mutex> lock(sourcesMutex);
	sources.insert(c);
	return c;
}

void Destroy(void *data)
{
	auto *c = static_cast<ChatSource *>(data);
	{
		std::lock_guard<std::mutex> lock(sourcesMutex);
		sources.erase(c);
	}
	if (c->browser) {
		obs_source_remove_active_child(c->source, c->browser);
		obs_source_release(c->browser);
	}
	delete c;
}

void Update(void *data, obs_data_t *settings)
{
	auto *c = static_cast<ChatSource *>(data);
	Read(c, settings);
	Apply(c);
}

void Defaults(obs_data_t *settings)
{
	obs_data_set_default_string(settings, "feed", FeedCombined.toUtf8().constData());
	obs_data_set_default_int(settings, "width", 400);
	obs_data_set_default_int(settings, "height", 600);
	obs_data_set_default_int(settings, "sb_size", 20);
	obs_data_set_default_int(settings, "sb_gap", 4);
	obs_data_set_default_int(settings, "sb_fade", 0);
	obs_data_set_default_bool(settings, "sb_logo", true);
	obs_data_set_default_bool(settings, "sb_badges", true);
	obs_data_set_default_string(settings, "css",
				    "body { background-color: rgba(0, 0, 0, 0); margin: 0px auto; overflow: hidden; }");
}

QString PlatformLabel(const QString &platform)
{
	if (platform == QStringLiteral("twitch"))
		return QStringLiteral("Twitch");
	if (platform == QStringLiteral("kick"))
		return QStringLiteral("Kick");
	if (platform == QStringLiteral("youtube"))
		return QStringLiteral("YouTube");
	if (platform == QStringLiteral("tiktok"))
		return QStringLiteral("TikTok");
	return QString::fromUtf8(obs_module_text("Sleepy.Combined"));
}

obs_properties_t *Properties(void *)
{
	obs_properties_t *props = obs_properties_create();
	obs_property_t *list = obs_properties_add_list(props, "feed", obs_module_text("ChatSource.Feed"),
						       OBS_COMBO_TYPE_LIST, OBS_COMBO_FORMAT_STRING);
	for (const FeedEntry &f : AccountManager::Instance()->Feeds()) {
		if (!f.source)
			continue;
		QString name = f.name;
		if (f.id == FeedCombined)
			name = QString::fromUtf8(obs_module_text("Sleepy.Combined"));
		else if (f.id == FeedActivity)
			name = QString::fromUtf8(obs_module_text("ChatSource.Activity"));
		else if (f.platform != QStringLiteral("combined"))
			name = QStringLiteral("%1 – %2").arg(PlatformLabel(f.platform), f.name);
		if (f.url.isEmpty())
			name += QString::fromUtf8(obs_module_text("ChatSource.NoLink"));
		obs_property_list_add_string(list, name.toUtf8().constData(), f.id.toUtf8().constData());
	}
	/* Streamer.bot: all platforms together or one of them */
	const bool sbOn = AccountManager::Instance()->StreamerBot().enabled;
	const struct {
		const char *id;
		const char *name;
	} sb[] = {{"sb:all", "ChatSource.SbAll"},
		  {"sb:twitch", "Twitch"},
		  {"sb:youtube", "YouTube"},
		  {"sb:kick", "Kick"}};
	for (const auto &e : sb) {
		QString name = QStringLiteral("Streamer.bot – ") + (QString::fromLatin1(e.id) == QLatin1String("sb:all")
									    ? QString::fromUtf8(obs_module_text(e.name))
									    : QString::fromLatin1(e.name));
		if (!sbOn)
			name += QString::fromUtf8(obs_module_text("ChatSource.SbOff"));
		obs_property_list_add_string(list, name.toUtf8().constData(), e.id);
	}
	obs_property_set_modified_callback(list, [](obs_properties_t *ps, obs_property_t *, obs_data_t *settings) {
		const bool on = IsStreamerBotFeed(QString::fromUtf8(obs_data_get_string(settings, "feed")));
		for (const char *name : {"sb_size", "sb_gap", "sb_fade", "sb_logo", "sb_badges"})
			obs_property_set_visible(obs_properties_get(ps, name), on);
		return true;
	});
	obs_properties_add_text(props, "info", obs_module_text("ChatSource.Info"), OBS_TEXT_INFO);
	obs_property_t *size =
		obs_properties_add_int_slider(props, "sb_size", obs_module_text("ChatSource.SbSize"), 8, 72, 1);
	obs_property_int_set_suffix(size, " px");
	obs_property_t *gap =
		obs_properties_add_int_slider(props, "sb_gap", obs_module_text("ChatSource.SbGap"), 0, 40, 1);
	obs_property_int_set_suffix(gap, " px");
	obs_property_t *fade =
		obs_properties_add_int(props, "sb_fade", obs_module_text("ChatSource.SbFade"), 0, 3600, 5);
	obs_property_int_set_suffix(fade, " s");
	obs_properties_add_bool(props, "sb_logo", obs_module_text("ChatSource.SbLogo"));
	obs_properties_add_bool(props, "sb_badges", obs_module_text("ChatSource.SbBadges"));
	obs_properties_add_int(props, "width", obs_module_text("ChatSource.Width"), 1, 8192, 1);
	obs_properties_add_int(props, "height", obs_module_text("ChatSource.Height"), 1, 8192, 1);
	obs_properties_add_text(props, "css", obs_module_text("ChatSource.Css"), OBS_TEXT_MULTILINE);
	return props;
}

uint32_t Width(void *data)
{
	return (uint32_t)static_cast<ChatSource *>(data)->width;
}

uint32_t Height(void *data)
{
	return (uint32_t)static_cast<ChatSource *>(data)->height;
}

void Render(void *data, gs_effect_t *)
{
	auto *c = static_cast<ChatSource *>(data);
	if (c->browser)
		obs_source_video_render(c->browser);
}

void EnumActive(void *data, obs_source_enum_proc_t callback, void *param)
{
	auto *c = static_cast<ChatSource *>(data);
	if (c->browser)
		callback(c->source, c->browser, param);
}

} // namespace

void RegisterChatSource()
{
	obs_source_info info = {};
	info.id = "dragoncast_chat";
	info.type = OBS_SOURCE_TYPE_INPUT;
	info.output_flags = OBS_SOURCE_VIDEO | OBS_SOURCE_CUSTOM_DRAW;
	info.get_name = GetName;
	info.create = Create;
	info.destroy = Destroy;
	info.update = Update;
	info.get_defaults = Defaults;
	info.get_properties = Properties;
	info.get_width = Width;
	info.get_height = Height;
	info.video_render = Render;
	info.enum_active_sources = EnumActive;
	info.icon_type = OBS_ICON_TYPE_BROWSER;
	obs_register_source(&info);

	/* A link changed in the settings: the sources follow */
	auto applyAll = []() {
		std::lock_guard<std::mutex> lock(sourcesMutex);
		for (ChatSource *c : sources)
			Apply(c);
	};
	QObject::connect(AccountManager::Instance(), &AccountManager::MultiChatChanged, applyAll);
	/* Another profile or new connection data: the overlay follows */
	QObject::connect(AccountManager::Instance(), &AccountManager::StreamerBotChanged, applyAll);
}
