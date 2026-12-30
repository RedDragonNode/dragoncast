/*
DragonCast - multistreaming plugin for OBS Studio
Copyright (C) 2026 RedDragonNode

This program is free software; you can redistribute it and/or modify
it under the terms of the GNU General Public License as published by
the Free Software Foundation; either version 2 of the License, or
(at your option) any later version.
*/

#include "streamerbot.hpp"
#include "net-websocket.hpp"

#include <obs-module.h>
#include <plugin-support.h>

#include <algorithm>

#include <QCryptographicHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QStringList>

static QString T(const char *key)
{
	return QString::fromUtf8(obs_module_text(key));
}

/* The action of data/streamerbot/DragonCast-StreamInfo.txt (see streamerbot/make-import.py) */
static const char *InfoActionId = "6d0b8c3e-2f4a-4e71-9b5d-1c8e7a3f2d64";
static const char *InfoActionName = "DragonCast Stream-Info";
/* How long the action may take to answer */
static const int InfoActionTimeoutMs = 20000;
/* Version of streamerbot/StreamInfoAction.cs (its const Version) */
static const int InfoActionVersion = 3;
static const int SearchTimeoutMs = 15000;

/* Streamer.bot's name of a platform */
static QString PlatformKey(int platform)
{
	switch (platform) {
	case PlatformTwitch:
		return QStringLiteral("twitch");
	case PlatformYouTube:
		return QStringLiteral("youtube");
	default:
		return QStringLiteral("kick");
	}
}

static int PlatformOf(const QString &source)
{
	const QString s = source.toLower();
	if (s == QLatin1String("twitch"))
		return PlatformTwitch;
	if (s == QLatin1String("youtube"))
		return PlatformYouTube;
	if (s == QLatin1String("kick"))
		return PlatformKick;
	return -1;
}

/* ---- Reading payloads: field names differ between platforms and versions,
 * so each value is looked up under the names Streamer.bot uses for it ---- */

static QJsonValue At(const QJsonObject &o, const QString &path)
{
	QJsonValue v = o;
	for (const QString &part : path.split(QLatin1Char('.'))) {
		if (!v.isObject())
			return QJsonValue();
		v = v.toObject().value(part);
	}
	return v;
}

static QString Text(const QJsonObject &o, const QStringList &paths)
{
	for (const QString &path : paths) {
		const QJsonValue v = At(o, path);
		if (v.isString() && !v.toString().isEmpty())
			return v.toString();
	}
	return QString();
}

static double Number(const QJsonObject &o, const QStringList &paths, double fallback = -1)
{
	for (const QString &path : paths) {
		const QJsonValue v = At(o, path);
		if (v.isDouble())
			return v.toDouble();
		if (v.isString()) {
			bool ok = false;
			const double d = v.toString().toDouble(&ok);
			if (ok)
				return d;
		}
	}
	return fallback;
}

static bool Flag(const QJsonObject &o, const QStringList &paths)
{
	for (const QString &path : paths) {
		const QJsonValue v = At(o, path);
		if (v.isBool())
			return v.toBool();
	}
	return false;
}

static const QStringList UserPaths = {
	QStringLiteral("user.name"),
	QStringLiteral("user.displayName"),
	QStringLiteral("user.display_name"),
	QStringLiteral("user.userName"),
	QStringLiteral("user.username"),
	QStringLiteral("user.login"),
	QStringLiteral("message.displayName"),
	QStringLiteral("displayName"),
	QStringLiteral("user_name"),
	QStringLiteral("userName"),
	QStringLiteral("username"),
	QStringLiteral("sender.username"),
	QStringLiteral("user_login"),
	QStringLiteral("user"),
	QStringLiteral("name"),
};

static const QStringList TextPaths = {
	QStringLiteral("message.message"), QStringLiteral("message.text"),
	QStringLiteral("message.content"), QStringLiteral("text"),
	QStringLiteral("message"),         QStringLiteral("content"),
	QStringLiteral("rawInput"),
};

/* Badge or emote lists: wherever the platform puts them */
static QList<ChatImage> Images(const QJsonObject &o, const QStringList &paths, const QStringList &namePaths,
			       bool kickEmotes = false)
{
	QList<ChatImage> list;
	for (const QString &path : paths) {
		const QJsonValue v = At(o, path);
		if (!v.isArray())
			continue;
		for (const QJsonValue &item : v.toArray()) {
			const QJsonObject e = item.toObject();
			ChatImage image;
			image.name = Text(e, namePaths);
			image.url =
				Text(e, {QStringLiteral("imageUrl"), QStringLiteral("image_url"), QStringLiteral("url"),
					 QStringLiteral("image.src"), QStringLiteral("image"), QStringLiteral("src")});
			/* Kick emotes come with their id only */
			const QString id = Text(e, {QStringLiteral("id")});
			if (image.url.isEmpty() && !id.isEmpty() && kickEmotes)
				image.url = QStringLiteral("https://files.kick.com/emotes/%1/fullsize").arg(id);
			if (!image.name.isEmpty() || !image.url.isEmpty())
				list.append(image);
		}
		if (!list.isEmpty())
			break;
	}
	return list;
}

/* The event's field names, for the log when something could not be read */
static QString Keys(const QJsonObject &o, const QString &prefix = QString())
{
	QStringList keys;
	for (auto it = o.begin(); it != o.end(); ++it) {
		const QString name = prefix + it.key();
		if (it.value().isObject() && prefix.count(QLatin1Char('.')) < 3)
			keys << Keys(it.value().toObject(), name + QLatin1Char('.'));
		else if (it.value().isArray() && it.value().toArray().first().isObject())
			keys << Keys(it.value().toArray().first().toObject(), name + QStringLiteral("[]."));
		else
			keys << name;
	}
	return keys.join(QStringLiteral(", "));
}

/* ======================================================================== */

StreamerBot *StreamerBot::Instance()
{
	static StreamerBot *instance = new StreamerBot();
	return instance;
}

bool StreamerBot::Active() const
{
	return AccountManager::Instance()->StreamerBot().enabled;
}

bool StreamerBot::Covers(int platform) const
{
	return platform >= 0 && platform < PlatformCount && started && Active() && ready && seen[platform];
}

bool StreamerBot::CanSend(int platform) const
{
	return Covers(platform) && authenticated;
}

void StreamerBot::Start()
{
	if (started)
		return;
	started = true;
	socket = new WebSocketClient(this);
	connect(socket, &WebSocketClient::Connected, this, [this]() { SetStatus(T("Sb.Waiting")); });
	connect(socket, &WebSocketClient::TextReceived, this, &StreamerBot::OnText);
	connect(socket, &WebSocketClient::Disconnected, this, [this](const QString &reason) {
		const bool was = ready;
		ready = false;
		authenticated = false;
		if (was)
			ChatHub::Instance()->NotifyInfo();
		if (!started || !Active())
			return;
		if (status != T("Sb.WrongPassword") && status != T("Sb.NeedPassword"))
			SetStatus(T("Sb.Offline").arg(reason));
		retry.start();
	});
	retry.setSingleShot(true);
	retry.setInterval(5000);
	connect(&retry, &QTimer::timeout, this, [this]() {
		if (started && Active() && !socket->IsOpen())
			Reconnect();
	});
	connect(AccountManager::Instance(), &AccountManager::StreamerBotChanged, this, &StreamerBot::Reconnect);
	Reconnect();
}

void StreamerBot::Stop()
{
	if (!started)
		return;
	started = false;
	retry.stop();
	disconnect(AccountManager::Instance(), nullptr, this, nullptr);
	if (socket)
		socket->Close();
	ready = false;
}

void StreamerBot::Reconnect()
{
	retry.stop();
	socket->Close();
	ready = false;
	authenticated = false;
	pending.clear();
	for (const QString &id : changes.keys())
		emit InfoChangeFailed(id, T("Info.NotConnected"));
	changes.clear();
	searches.clear();
	versionRequest.clear();
	actionVersion = 0;
	SetAction(ActionUnknown);
	openBroadcast.clear();
	for (int p = 0; p < PlatformCount; p++) {
		seen[p] = false;
		info[p] = StreamInfoEntry();
		info[p].platform = p;
		info[p].label = QStringLiteral("Streamer.bot");
	}
	ChatHub::Instance()->NotifyInfo();

	const StreamerBotSettings s = AccountManager::Instance()->StreamerBot();
	if (!s.enabled) {
		SetStatus(T("Sb.Off"));
		return;
	}
	SetStatus(T("Sb.Connecting"));
	const QString url = QStringLiteral("ws://%1:%2%3").arg(s.host).arg(s.port).arg(s.endpoint);
	socket->Open(url);
}

void StreamerBot::SetStatus(const QString &text)
{
	if (status == text)
		return;
	status = text;
	emit StatusChanged();
}

QString StreamerBot::Request(const QString &name, QJsonObject body)
{
	const QString id = QStringLiteral("dc%1").arg(++nextId);
	body.insert(QStringLiteral("request"), name);
	body.insert(QStringLiteral("id"), id);
	pending.insert(id, name);
	socket->Send(QJsonDocument(body).toJson(QJsonDocument::Compact));
	return id;
}

void StreamerBot::OnText(const QByteArray &text)
{
	const QJsonObject o = QJsonDocument::fromJson(text).object();
	if (o.isEmpty())
		return;
	if (o.value(QStringLiteral("request")).toString() == QLatin1String("Hello")) {
		OnHello(o);
		return;
	}
	if (o.value(QStringLiteral("event")).isObject()) {
		const QJsonObject e = o.value(QStringLiteral("event")).toObject();
		OnEvent(e.value(QStringLiteral("source")).toString(), e.value(QStringLiteral("type")).toString(),
			o.value(QStringLiteral("data")).toObject());
		return;
	}
	if (o.contains(QStringLiteral("id")))
		OnResponse(o);
}

void StreamerBot::OnHello(const QJsonObject &hello)
{
	version = At(hello, QStringLiteral("info.version")).toString();
	const QJsonObject auth = hello.value(QStringLiteral("authentication")).toObject();
	const QString password = AccountManager::Instance()->StreamerBot().password;
	if (!auth.isEmpty()) {
		if (password.isEmpty()) {
			SetStatus(T("Sb.NeedPassword"));
			socket->Close();
			return;
		}
		/* base64(sha256(base64(sha256(password + salt)) + challenge)) */
		const QByteArray secret =
			QCryptographicHash::hash((password + auth.value(QStringLiteral("salt")).toString()).toUtf8(),
						 QCryptographicHash::Sha256)
				.toBase64();
		const QByteArray answer =
			QCryptographicHash::hash(secret + auth.value(QStringLiteral("challenge")).toString().toUtf8(),
						 QCryptographicHash::Sha256)
				.toBase64();
		Request(QStringLiteral("Authenticate"),
			QJsonObject{{QStringLiteral("authentication"), QString::fromLatin1(answer)}});
		return;
	}
	/* No password on the server: reading works, sending does not */
	authenticated = false;
	Subscribe();
}

void StreamerBot::Subscribe()
{
	ready = true;
	SetStatus(version.isEmpty() ? T("Sb.Connected") : T("Sb.ConnectedVersion").arg(version));
	const QJsonObject events{
		{QStringLiteral("Twitch"),
		 QJsonArray{QStringLiteral("ChatMessage"), QStringLiteral("Follow"), QStringLiteral("Sub"),
			    QStringLiteral("ReSub"), QStringLiteral("GiftSub"), QStringLiteral("GiftBomb"),
			    QStringLiteral("Cheer"), QStringLiteral("Raid"), QStringLiteral("RewardRedemption"),
			    QStringLiteral("ViewerCountUpdate"), QStringLiteral("StreamUpdate"),
			    QStringLiteral("StreamOnline"), QStringLiteral("StreamOffline")}},
		{QStringLiteral("YouTube"),
		 QJsonArray{QStringLiteral("Message"), QStringLiteral("SuperChat"), QStringLiteral("SuperSticker"),
			    QStringLiteral("NewSponsor"), QStringLiteral("MemberMileStone"),
			    QStringLiteral("MembershipGift"), QStringLiteral("NewSubscriber"),
			    QStringLiteral("BroadcastStarted"), QStringLiteral("BroadcastUpdated"),
			    QStringLiteral("BroadcastEnded"), QStringLiteral("BroadcastMonitoringStarted"),
			    QStringLiteral("StatisticsUpdated")}},
		{QStringLiteral("Kick"),
		 QJsonArray{QStringLiteral("ChatMessage"), QStringLiteral("Follow"), QStringLiteral("Subscription"),
			    QStringLiteral("Resubscription"), QStringLiteral("GiftSubscription"),
			    QStringLiteral("MassGiftSubscription"), QStringLiteral("KicksGifted"),
			    QStringLiteral("RewardRedemption"), QStringLiteral("ViewerCountUpdate"),
			    QStringLiteral("ChannelUpdate"), QStringLiteral("StreamOnline"),
			    QStringLiteral("StreamOffline")}},
		/* Answers of the DragonCast Stream-Info action (CPH.WebsocketBroadcastJson) */
		{QStringLiteral("General"), QJsonArray{QStringLiteral("Custom")}},
	};
	Request(QStringLiteral("Subscribe"), QJsonObject{{QStringLiteral("events"), events}});
	Request(QStringLiteral("GetBroadcaster"), QJsonObject());
	CheckAction();
	ChatHub::Instance()->NotifyInfo();
}

void StreamerBot::OnResponse(const QJsonObject &response)
{
	const QString id = response.value(QStringLiteral("id")).toString();
	const QString request = pending.take(id);
	const bool ok = response.value(QStringLiteral("status")).toString() != QLatin1String("error");
	if (request == QLatin1String("Authenticate")) {
		if (!ok) {
			SetStatus(T("Sb.WrongPassword"));
			socket->Close();
			return;
		}
		authenticated = true;
		Subscribe();
	} else if (request == QLatin1String("GetBroadcaster")) {
		/* Platforms signed in to Streamer.bot: "connected" lists them,
		 * "platforms" has the details */
		const QJsonValue connected = response.value(QStringLiteral("connected"));
		for (const QJsonValue &v : connected.toArray()) {
			const int p = PlatformOf(v.toString());
			if (p >= 0)
				MarkSeen(p);
		}
		const QJsonObject platforms = response.value(QStringLiteral("platforms")).toObject();
		for (auto it = platforms.begin(); it != platforms.end(); ++it) {
			const int p = PlatformOf(it.key());
			if (p < 0)
				continue;
			const QString name =
				Text(it.value().toObject(),
				     {QStringLiteral("broadcastUserName"), QStringLiteral("broadcastUser"),
				      QStringLiteral("broadcasterUserName"), QStringLiteral("broadcasterLogin")});
			if (!name.isEmpty())
				info[p].label = QStringLiteral("%1 (Streamer.bot)").arg(name);
			MarkSeen(p);
		}
		ChatHub::Instance()->NotifyInfo();
	} else if (request == QLatin1String("GetActions")) {
		bool found = false;
		for (const QJsonValue &v : response.value(QStringLiteral("actions")).toArray()) {
			const QJsonObject a = v.toObject();
			if (a.value(QStringLiteral("id")).toString() == QLatin1String(InfoActionId) ||
			    a.value(QStringLiteral("name")).toString() == QLatin1String(InfoActionName))
				found = true;
		}
		if (!(ok && found))
			actionVersion = 0;
		SetAction(ok && found ? ActionInstalled : ActionMissing);
		if (action == ActionInstalled)
			AskActionVersion();
	} else if (request == QLatin1String("DoAction") && !ok) {
		const QString error = response.value(QStringLiteral("error")).toString();
		if (changes.remove(id)) {
			emit InfoChangeFailed(id, error.isEmpty() ? T("Info.NoAnswer") : error);
			CheckAction();
		} else if (searches.remove(id)) {
			emit CategoriesFound(id, QString(), QJsonArray(), error.isEmpty() ? T("Info.NoAnswer") : error);
		} else if (id == versionRequest) {
			versionRequest.clear();
		}
	} else if (request == QLatin1String("SendMessage") && !ok) {
		const QString error = response.value(QStringLiteral("error")).toString();
		for (int p = 0; p < PlatformCount; p++)
			if (Covers(p))
				emit ChatHub::Instance()
					-> SendFailed(p, error.isEmpty() ? T("Chat.CannotSend") : error);
	}
}

void StreamerBot::MarkSeen(int platform)
{
	if (seen[platform])
		return;
	seen[platform] = true;
	ChatHub::Instance()->NotifyInfo();
}

void StreamerBot::Send(int platform, const QString &text)
{
	if (!CanSend(platform) || text.trimmed().isEmpty())
		return;
	Request(QStringLiteral("SendMessage"), QJsonObject{{QStringLiteral("platform"), PlatformKey(platform)},
							   {QStringLiteral("message"), text},
							   {QStringLiteral("bot"), false},
							   {QStringLiteral("internal"), true}});
}

QList<StreamInfoEntry> StreamerBot::Entries() const
{
	QList<StreamInfoEntry> list;
	for (int p = 0; p < PlatformCount; p++)
		if (Covers(p))
			list.append(info[p]);
	return list;
}

void StreamerBot::OnEvent(const QString &source, const QString &type, const QJsonObject &data)
{
	if (source == QLatin1String("General") && type == QLatin1String("Custom")) {
		OnCustom(data);
		return;
	}
	const int p = PlatformOf(source);
	if (p < 0)
		return;
	MarkSeen(p);

	ChatHub *hub = ChatHub::Instance();
	const QDateTime now = QDateTime::currentDateTime();
	const QString user = Text(data, UserPaths);
	bool understood = true;

	auto activity = [&](const QString &kind, const QString &who, const QString &detail) {
		if (who.isEmpty())
			understood = false;
		ActivityEvent a;
		a.platform = p;
		a.type = kind;
		a.user = who.isEmpty() ? T("Sb.Someone") : who;
		a.detail = detail;
		a.time = now;
		hub->AddActivity(a);
	};
	auto count = [&](const QStringList &paths, const char *key) {
		const double n = Number(data, paths);
		return n >= 0 ? T(key).arg((qint64)n) : QString();
	};
	auto setInfo = [&](std::function<void(StreamInfoEntry &)> change) {
		change(info[p]);
		hub->NotifyInfo();
	};

	if (type == QLatin1String("ChatMessage") || type == QLatin1String("Message")) {
		ChatMessage m;
		m.platform = p;
		m.author = user;
		m.text = Text(data, TextPaths);
		m.color = Text(data, {QStringLiteral("message.color"), QStringLiteral("user.color"),
				      QStringLiteral("color")});
		m.time = now;
		const double role = Number(data, {QStringLiteral("message.role"), QStringLiteral("user.role")}, 0);
		m.owner = role >= 4 ||
			  Flag(data, {QStringLiteral("user.isOwner"), QStringLiteral("user.isBroadcaster")});
		m.moderator = role == 3 ||
			      Flag(data, {QStringLiteral("user.isModerator"), QStringLiteral("user.isMod")});
		m.member = Flag(data, {QStringLiteral("message.subscriber"), QStringLiteral("user.isSponsor"),
				       QStringLiteral("user.isSubscribed"), QStringLiteral("user.subscribed")});
		m.badges = Images(data,
				  {QStringLiteral("message.badges"), QStringLiteral("user.badges"),
				   QStringLiteral("badges"), QStringLiteral("sender.identity.badges"),
				   QStringLiteral("user.identity.badges")},
				  {QStringLiteral("name"), QStringLiteral("type"), QStringLiteral("text"),
				   QStringLiteral("title")});
		m.emotes = Images(data,
				  {QStringLiteral("message.emotes"), QStringLiteral("emotes"), QStringLiteral("parts"),
				   QStringLiteral("message.parts")},
				  {QStringLiteral("name"), QStringLiteral("code"), QStringLiteral("text")},
				  p == PlatformKick);
		understood = !m.author.isEmpty() && !m.text.isEmpty();
		if (understood)
			hub->AddMessage(m);
	} else if (type == QLatin1String("Follow") || type == QLatin1String("NewSubscriber")) {
		activity(QStringLiteral("follow"), user, QString());
	} else if (type == QLatin1String("Sub") || type == QLatin1String("Subscription") ||
		   type == QLatin1String("NewSponsor")) {
		activity(p == PlatformYouTube ? QStringLiteral("member") : QStringLiteral("sub"), user,
			 Text(data, {QStringLiteral("levelName"), QStringLiteral("tier")}));
	} else if (type == QLatin1String("ReSub") || type == QLatin1String("Resubscription")) {
		activity(QStringLiteral("resub"), user,
			 count({QStringLiteral("cumulativeMonths"), QStringLiteral("months"),
				QStringLiteral("duration")},
			       "Sb.Months"));
	} else if (type == QLatin1String("MemberMileStone")) {
		activity(QStringLiteral("milestone"), user,
			 count({QStringLiteral("months"), QStringLiteral("memberMonths")}, "Sb.Months"));
	} else if (type == QLatin1String("GiftSub") || type == QLatin1String("GiftSubscription")) {
		activity(QStringLiteral("gift"), user,
			 Text(data, {QStringLiteral("recipientDisplayName"), QStringLiteral("recipient.userName"),
				     QStringLiteral("recipient.name"), QStringLiteral("recipientUsername")}));
	} else if (type == QLatin1String("GiftBomb") || type == QLatin1String("MassGiftSubscription") ||
		   type == QLatin1String("MembershipGift")) {
		activity(QStringLiteral("gift"), user,
			 count({QStringLiteral("gifts"), QStringLiteral("total"), QStringLiteral("count"),
				QStringLiteral("subBombCount"), QStringLiteral("quantity")},
			       "Sb.Gifts"));
	} else if (type == QLatin1String("Cheer")) {
		activity(QStringLiteral("cheer"), user,
			 count({QStringLiteral("message.bits"), QStringLiteral("bits")}, "Sb.Bits"));
	} else if (type == QLatin1String("KicksGifted")) {
		activity(QStringLiteral("cheer"), user,
			 count({QStringLiteral("kicks"), QStringLiteral("amount"), QStringLiteral("gift.amount")},
			       "Sb.Kicks"));
	} else if (type == QLatin1String("Raid")) {
		const QString from = Text(data, {QStringLiteral("from_broadcaster_user_name"),
						 QStringLiteral("from_broadcaster_user_login")});
		activity(QStringLiteral("raid"), from.isEmpty() ? user : from,
			 count({QStringLiteral("viewers"), QStringLiteral("viewerCount")}, "Sb.Raiders"));
	} else if (type == QLatin1String("RewardRedemption")) {
		activity(QStringLiteral("redeem"), user,
			 Text(data, {QStringLiteral("reward.title"), QStringLiteral("rewardTitle"),
				     QStringLiteral("title")}));
	} else if (type == QLatin1String("SuperChat") || type == QLatin1String("SuperSticker")) {
		const QString amount = Text(data, {QStringLiteral("amount"), QStringLiteral("displayString"),
						   QStringLiteral("amountDisplayString")});
		activity(type == QLatin1String("SuperChat") ? QStringLiteral("superchat") : QStringLiteral("sticker"),
			 user, amount);
		const QString text = Text(data, {QStringLiteral("message"), QStringLiteral("text")});
		if (!text.isEmpty() && !user.isEmpty()) {
			ChatMessage m;
			m.platform = p;
			m.author = user;
			m.text = text;
			m.highlight = amount;
			m.time = now;
			hub->AddMessage(m);
		}
	} else if (type == QLatin1String("ViewerCountUpdate") || type == QLatin1String("StatisticsUpdated")) {
		const double viewers = Number(data, {QStringLiteral("viewers"), QStringLiteral("viewerCount"),
						     QStringLiteral("concurrentViewers"), QStringLiteral("count")});
		understood = viewers >= 0;
		if (understood)
			setInfo([viewers](StreamInfoEntry &e) {
				e.viewers = (int)viewers;
				e.live = true;
			});
	} else if (p == PlatformYouTube && type.startsWith(QLatin1String("Broadcast"))) {
		if (type == QLatin1String("BroadcastStarted")) {
			info[p].live = true;
		} else if (type == QLatin1String("BroadcastEnded")) {
			info[p].live = false;
			info[p].viewers = -1;
		}
		understood = SetBroadcast(data);
		if (type == QLatin1String("BroadcastEnded"))
			openBroadcast.clear();
		if (!understood)
			hub->NotifyInfo();
	} else if (type == QLatin1String("StreamOnline")) {
		const QString title = Text(data, {QStringLiteral("title")});
		setInfo([title](StreamInfoEntry &e) {
			e.live = true;
			if (!title.isEmpty())
				e.title = title;
		});
	} else if (type == QLatin1String("StreamOffline")) {
		setInfo([](StreamInfoEntry &e) {
			e.live = false;
			e.viewers = -1;
		});
	} else if (type == QLatin1String("StreamUpdate") || type == QLatin1String("ChannelUpdate")) {
		const QString title =
			Text(data, {QStringLiteral("status"), QStringLiteral("title"), QStringLiteral("streamTitle")});
		const QString category = Text(data, {QStringLiteral("game.name"), QStringLiteral("category.name"),
						     QStringLiteral("categoryName"), QStringLiteral("category")});
		understood = !title.isEmpty() || !category.isEmpty();
		setInfo([title, category](StreamInfoEntry &e) {
			if (!title.isEmpty())
				e.title = title;
			if (!category.isEmpty())
				e.categoryName = category;
		});
	}

	/* Field names only, never what was written */
	const QString key = source + QLatin1Char('.') + type;
	if (!understood && !logged.contains(key)) {
		logged.insert(key);
		obs_log(LOG_INFO, "Streamer.bot %s: fields not understood (%s)", key.toUtf8().constData(),
			Keys(data).toUtf8().constData());
	}
}

/* The names Streamer.bot sets YouTube categories by; events carry the number only */
static QString YouTubeCategoryName(const QString &id)
{
	static const QHash<QString, QString> names = {
		{QStringLiteral("1"), QStringLiteral("Film & Animation")},
		{QStringLiteral("2"), QStringLiteral("Autos & Vehicles")},
		{QStringLiteral("10"), QStringLiteral("Music")},
		{QStringLiteral("15"), QStringLiteral("Pets & Animals")},
		{QStringLiteral("17"), QStringLiteral("Sports")},
		{QStringLiteral("19"), QStringLiteral("Travel & Events")},
		{QStringLiteral("20"), QStringLiteral("Gaming")},
		{QStringLiteral("22"), QStringLiteral("People & Blogs")},
		{QStringLiteral("23"), QStringLiteral("Comedy")},
		{QStringLiteral("24"), QStringLiteral("Entertainment")},
		{QStringLiteral("25"), QStringLiteral("News & Politics")},
		{QStringLiteral("26"), QStringLiteral("Howto & Style")},
		{QStringLiteral("27"), QStringLiteral("Education")},
		{QStringLiteral("28"), QStringLiteral("Science & Technology")},
		{QStringLiteral("29"), QStringLiteral("Nonprofits & Activism")},
	};
	return names.value(id);
}

bool StreamerBot::SetBroadcast(const QJsonObject &data)
{
	/* The fields directly, or inside "broadcast", depending on the version */
	const QJsonValue inner = data.value(QStringLiteral("broadcast"));
	const QJsonObject b = inner.isObject() ? inner.toObject() : data;
	const QString id = b.value(QStringLiteral("id")).toString();
	if (id.isEmpty())
		return false;
	const QString state = b.value(QStringLiteral("status")).toString();
	const QString privacy = b.value(QStringLiteral("privacy")).toString().toLower();
	const bool over = state == QLatin1String("complete") || state == QLatin1String("revoked");
	if (over && !openBroadcast.isEmpty() && openBroadcast != id) {
		/* An older one ended while the next one waits: that one stays */
		emit BroadcastReported(id, privacy, state);
		return true;
	}
	openBroadcast = over ? QString() : id;
	static const QSet<QString> waiting{QStringLiteral("created"), QStringLiteral("ready"),
					   QStringLiteral("testStarting"), QStringLiteral("testing")};
	if (waiting.contains(state))
		waitingBroadcast = QJsonObject{{QStringLiteral("id"), id},
					       {QStringLiteral("title"), b.value(QStringLiteral("title"))},
					       {QStringLiteral("categoryId"), b.value(QStringLiteral("categoryId"))}};
	else if (!state.isEmpty())
		waitingBroadcast = QJsonObject();
	StreamInfoEntry &e = info[PlatformYouTube];
	if (e.key != id) {
		e.title.clear();
		e.categoryName.clear();
		e.description.clear();
		e.privacy.clear();
	}
	e.key = id;
	const QString title = b.value(QStringLiteral("title")).toString();
	const QString description = b.value(QStringLiteral("description")).toString();
	const QString category = YouTubeCategoryName(b.value(QStringLiteral("categoryId")).toString());
	if (!title.isEmpty())
		e.title = title;
	if (!category.isEmpty())
		e.categoryName = category;
	if (!description.isEmpty())
		e.description = description;
	if (!privacy.isEmpty())
		e.privacy = privacy;
	if (state == QLatin1String("live")) {
		e.live = true;
	} else if (over) {
		/* Over: its visibility no longer matters for the next stream */
		e.live = false;
		e.viewers = -1;
		e.privacy.clear();
	}
	ChatHub::Instance()->NotifyInfo();
	emit BroadcastReported(id, privacy, state);
	return true;
}

/* ---- Title, category and visibility through the DragonCast Stream-Info action ---- */

void StreamerBot::SetAction(ActionState state)
{
	if (action == state)
		return;
	action = state;
	emit ActionChanged();
}

void StreamerBot::CheckAction()
{
	if (ready)
		Request(QStringLiteral("GetActions"), QJsonObject());
}

int StreamerBot::LatestActionVersion()
{
	return InfoActionVersion;
}

bool StreamerBot::CanSearch() const
{
	return ready && action == ActionInstalled && actionVersion >= 2 && Covers(PlatformTwitch);
}

bool StreamerBot::CanEditYouTube() const
{
	return ready && action == ActionInstalled && actionVersion >= 3 && Covers(PlatformYouTube);
}

QString StreamerBot::CallAction(QJsonObject args)
{
	/* The request id travels along, so the broadcast answer finds its way back */
	const QString id = QStringLiteral("dc%1").arg(nextId + 1);
	args.insert(QStringLiteral("dcRequestId"), id);
	Request(QStringLiteral("DoAction"),
		QJsonObject{{QStringLiteral("action"),
			     QJsonObject{{QStringLiteral("id"), QLatin1String(InfoActionId)},
					 {QStringLiteral("name"), QLatin1String(InfoActionName)}}},
			    {QStringLiteral("args"), args}});
	return id;
}

/* The first action answers a version question like an empty change: version 1 */
void StreamerBot::AskActionVersion()
{
	if (!ready || !versionRequest.isEmpty())
		return;
	const QString id = CallAction(QJsonObject{{QStringLiteral("dcMode"), QStringLiteral("version")}});
	versionRequest = id;
	QTimer::singleShot(InfoActionTimeoutMs, this, [this, id]() {
		if (versionRequest == id)
			versionRequest.clear();
	});
}

QString StreamerBot::SearchCategories(const QString &query)
{
	if (!CanSearch() || query.trimmed().isEmpty())
		return QString();
	const QString id = CallAction(QJsonObject{{QStringLiteral("dcMode"), QStringLiteral("search")},
						  {QStringLiteral("dcQuery"), query.trimmed()}});
	searches.insert(id);
	QTimer::singleShot(SearchTimeoutMs, this, [this, id]() {
		if (searches.remove(id))
			emit CategoriesFound(id, QString(), QJsonArray(), T("Info.NoAnswer"));
	});
	return id;
}

QString StreamerBot::ChangeInfo(const InfoChange &change)
{
	if (!ready || action != ActionInstalled)
		return QString();
	QJsonObject args{{QStringLiteral("dcTitle"), change.title.trimmed()},
			 {QStringLiteral("dcCategory"), change.category.trimmed()},
			 {QStringLiteral("dcYouTubeCategory"), change.youtubeCategory.trimmed()},
			 {QStringLiteral("dcYouTubeDescription"), change.youtubeDescription.trimmed()},
			 {QStringLiteral("dcYouTubePrivacy"), change.youtubePrivacy},
			 {QStringLiteral("dcYouTubeId"), change.youtubeId.isEmpty() && change.platforms[PlatformYouTube]
								 ? openBroadcast
								 : change.youtubeId}};
	static const char *names[PlatformCount] = {"Twitch", "YouTube", "Kick"};
	for (int p = 0; p < PlatformCount; p++) {
		const QString name = QString::fromLatin1(names[p]);
		args.insert(QStringLiteral("dc") + name,
			    change.platforms[p] && Covers(p) ? QStringLiteral("true") : QStringLiteral("false"));
		args.insert(QStringLiteral("dcTitle") + name, change.ownTitle[p].trimmed());
		if (p != PlatformYouTube)
			args.insert(QStringLiteral("dcCategory") + name, change.ownCategory[p].trimmed());
	}
	if (!change.twitchCategoryId.isEmpty())
		args.insert(QStringLiteral("dcCategoryIdTwitch"), change.twitchCategoryId);
	const QString id = CallAction(args);
	changes.insert(id, change);
	QTimer::singleShot(InfoActionTimeoutMs, this, [this, id]() {
		if (changes.remove(id))
			emit InfoChangeFailed(id, T("Info.NoAnswer"));
	});
	return id;
}

void StreamerBot::OnCustom(const QJsonObject &data)
{
	/* Other actions broadcast too: only our answers count */
	QJsonObject o = data;
	if (!o.value(QStringLiteral("dragoncast")).isString() && o.value(QStringLiteral("data")).isObject())
		o = o.value(QStringLiteral("data")).toObject();
	const QString kind = o.value(QStringLiteral("dragoncast")).toString();
	const QString id = o.value(QStringLiteral("requestId")).toString();
	if (id.isEmpty())
		return;
	if (id == versionRequest &&
	    (kind == QLatin1String("streaminfo-version") || kind == QLatin1String("streaminfo-result"))) {
		versionRequest.clear();
		actionVersion = kind == QLatin1String("streaminfo-version")
					? std::max(1, o.value(QStringLiteral("version")).toInt())
					: 1;
		obs_log(LOG_INFO, "Streamer.bot action \"%s\" version %d (latest %d)", InfoActionName, actionVersion,
			InfoActionVersion);
		emit ActionChanged();
		/* From version 3 on: the YouTube stream that was there before we connected */
		SetBroadcast(o.value(QStringLiteral("youtube")).toObject());
		/* It only knows running ones: a waiting one was reported earlier */
		if (openBroadcast.isEmpty() && Covers(PlatformYouTube))
			SetBroadcast(waitingBroadcast);
		return;
	}
	if (kind == QLatin1String("category-search")) {
		if (searches.remove(id))
			emit CategoriesFound(id, o.value(QStringLiteral("query")).toString(),
					     o.value(QStringLiteral("results")).toArray(),
					     o.value(QStringLiteral("error")).toString());
		return;
	}
	if (kind != QLatin1String("streaminfo-result") || !changes.contains(id))
		return;
	const InfoChange change = changes.take(id);
	const QJsonObject results = o.value(QStringLiteral("results")).toObject();

	/* Show what was set right away; the platforms' own update events follow */
	for (int p = 0; p < PlatformCount; p++) {
		const QJsonObject r = results.value(PlatformKey(p)).toObject();
		if (r.isEmpty())
			continue;
		if (r.value(QStringLiteral("title")).toString() == QLatin1String("ok"))
			info[p].title = change.ownTitle[p].trimmed().isEmpty() ? change.title.trimmed()
									       : change.ownTitle[p].trimmed();
		if (r.value(QStringLiteral("category")).toString() == QLatin1String("ok")) {
			const QString name = r.value(QStringLiteral("name")).toString();
			if (!name.isEmpty())
				info[p].categoryName = name;
			else if (p == PlatformYouTube)
				info[p].categoryName = change.youtubeCategory.trimmed();
			else
				info[p].categoryName = change.ownCategory[p].trimmed().isEmpty()
							       ? change.category.trimmed()
							       : change.ownCategory[p].trimmed();
		}
	}
	const QString privacy =
		results.value(PlatformKey(PlatformYouTube)).toObject().value(QStringLiteral("privacy")).toString();
	StreamInfoEntry &youtube = info[PlatformYouTube];
	if (privacy == QLatin1String("ok") && (change.youtubeId.isEmpty() || change.youtubeId == youtube.key))
		youtube.privacy = change.youtubePrivacy;
	if (results.value(PlatformKey(PlatformYouTube)).toObject().value(QStringLiteral("description")).toString() ==
	    QLatin1String("ok"))
		youtube.description = change.youtubeDescription.trimmed();

	/* Statuses only, never the title itself */
	QStringList summary;
	for (auto it = results.begin(); it != results.end(); ++it) {
		const QJsonObject r = it.value().toObject();
		summary << QStringLiteral("%1 title=%2 category=%3 description=%4 privacy=%5%6")
				   .arg(it.key(), r.value(QStringLiteral("title")).toString(),
					r.value(QStringLiteral("category")).toString(),
					r.value(QStringLiteral("description")).toString(QStringLiteral("skipped")),
					r.value(QStringLiteral("privacy")).toString(QStringLiteral("skipped")),
					r.value(QStringLiteral("error")).toString().isEmpty()
						? QString()
						: QStringLiteral(" (error)"));
	}
	obs_log(LOG_INFO, "Streamer.bot stream info changed: %s",
		summary.join(QStringLiteral("; ")).toUtf8().constData());
	ChatHub::Instance()->NotifyInfo();
	emit InfoChangeResult(id, results);
}
