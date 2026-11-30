/*
DragonCast - multistreaming plugin for OBS Studio
Copyright (C) 2026 RedDragonNode

This program is free software; you can redistribute it and/or modify
it under the terms of the GNU General Public License as published by
the Free Software Foundation; either version 2 of the License, or
(at your option) any later version.
*/

#include "net-http.hpp"

#include <curl/curl.h>

#include <QCoreApplication>
#include <QJsonDocument>
#include <QPointer>
#include <QThreadPool>
#include <QUrl>

#include <atomic>
#include <chrono>
#include <thread>

static std::atomic<bool> shuttingDown{false};
static std::atomic<int> activeStreams{0};

static QThreadPool *Pool()
{
	static QThreadPool *pool = []() {
		auto *p = new QThreadPool();
		p->setMaxThreadCount(4);
		return p;
	}();
	return pool;
}

HttpRequest &HttpRequest::Json(const QJsonObject &object)
{
	body = QJsonDocument(object).toJson(QJsonDocument::Compact);
	return Header("Content-Type", "application/json");
}

HttpRequest &HttpRequest::Form(const QList<QPair<QString, QString>> &fields)
{
	body = Http::Query(fields).toUtf8();
	return Header("Content-Type", "application/x-www-form-urlencoded");
}

QJsonObject HttpResponse::Json() const
{
	return QJsonDocument::fromJson(body).object();
}

QString HttpResponse::ErrorText() const
{
	if (!error.isEmpty())
		return error;
	const QJsonObject json = Json();
	QString message;
	if (json.value(QStringLiteral("error")).isObject())
		message = json.value(QStringLiteral("error")).toObject().value(QStringLiteral("message")).toString();
	if (message.isEmpty())
		message = json.value(QStringLiteral("message")).toString();
	if (message.isEmpty())
		message = json.value(QStringLiteral("error_description")).toString();
	if (message.isEmpty() && json.value(QStringLiteral("error")).isString())
		message = json.value(QStringLiteral("error")).toString();
	if (message.isEmpty())
		message = QString::fromUtf8(body.left(200));
	return QStringLiteral("HTTP %1: %2").arg(status).arg(message);
}

namespace Http {

void GlobalInit()
{
	curl_global_init(CURL_GLOBAL_DEFAULT);
}

void Shutdown()
{
	shuttingDown = true;
	Pool()->clear();
	Pool()->waitForDone(5000);
	/* Streams notice the flag within a second */
	for (int i = 0; i < 50 && activeStreams > 0; i++)
		std::this_thread::sleep_for(std::chrono::milliseconds(100));
}

static size_t WriteBody(char *data, size_t size, size_t count, void *user)
{
	static_cast<QByteArray *>(user)->append(data, (qsizetype)(size * count));
	return size * count;
}

static int Abort(void *, curl_off_t, curl_off_t, curl_off_t, curl_off_t)
{
	return shuttingDown ? 1 : 0;
}

HttpResponse Send(const HttpRequest &request)
{
	HttpResponse response;
	CURL *curl = curl_easy_init();
	if (!curl) {
		response.error = QStringLiteral("curl_easy_init failed");
		return response;
	}

	const QByteArray url = request.url.toUtf8();
	curl_easy_setopt(curl, CURLOPT_URL, url.constData());
	curl_easy_setopt(curl, CURLOPT_CUSTOMREQUEST, request.method.constData());
	if (request.method != "GET" && request.method != "DELETE") {
		curl_easy_setopt(curl, CURLOPT_POSTFIELDS, request.body.constData());
		curl_easy_setopt(curl, CURLOPT_POSTFIELDSIZE, (long)request.body.size());
	}
	curl_slist *headers = nullptr;
	for (const auto &h : request.headers)
		headers = curl_slist_append(headers, (h.first + ": " + h.second).constData());
	headers = curl_slist_append(headers, "Accept: application/json");
	curl_easy_setopt(curl, CURLOPT_HTTPHEADER, headers);
	curl_easy_setopt(curl, CURLOPT_USERAGENT, "DragonCast-OBS-Plugin/1.0");
	curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, WriteBody);
	curl_easy_setopt(curl, CURLOPT_WRITEDATA, &response.body);
	curl_easy_setopt(curl, CURLOPT_FOLLOWLOCATION, 1L);
	curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT, 10L);
	curl_easy_setopt(curl, CURLOPT_TIMEOUT, 20L);
	curl_easy_setopt(curl, CURLOPT_NOSIGNAL, 1L);
	curl_easy_setopt(curl, CURLOPT_SSL_OPTIONS, (long)(CURLSSLOPT_REVOKE_BEST_EFFORT | CURLSSLOPT_NATIVE_CA));
	curl_easy_setopt(curl, CURLOPT_NOPROGRESS, 0L);
	curl_easy_setopt(curl, CURLOPT_XFERINFOFUNCTION, Abort);

	const CURLcode code = curl_easy_perform(curl);
	if (code != CURLE_OK)
		response.error = QString::fromUtf8(curl_easy_strerror(code));
	curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &response.status);

	curl_slist_free_all(headers);
	curl_easy_cleanup(curl);
	return response;
}

void Async(const HttpRequest &request, QObject *context, std::function<void(const HttpResponse &)> done)
{
	if (shuttingDown)
		return;
	QPointer<QObject> guard(context);
	Pool()->start([request, guard, done]() {
		HttpResponse response = Send(request);
		if (shuttingDown)
			return;
		QMetaObject::invokeMethod(
			QCoreApplication::instance(),
			[guard, done, response]() {
				if (guard && done && !shuttingDown)
					done(response);
			},
			Qt::QueuedConnection);
	});
}

namespace {

struct StreamState {
	CURL *curl = nullptr;
	StreamHandle cancel;
	QPointer<QObject> guard;
	std::function<void(const QByteArray &)> onObject;
	long status = 0;
	QByteArray errorBody;
	/* The object being read and where in it we are */
	QByteArray current;
	int depth = 0;
	bool inString = false;
	bool escape = false;
};

bool Stopped(const StreamState *s)
{
	return shuttingDown || s->cancel->load();
}

void Deliver(StreamState *s, const QByteArray &object)
{
	QPointer<QObject> guard = s->guard;
	StreamHandle cancel = s->cancel;
	auto onObject = s->onObject;
	QMetaObject::invokeMethod(
		QCoreApplication::instance(),
		[guard, cancel, onObject, object]() {
			if (guard && onObject && !shuttingDown && !cancel->load())
				onObject(object);
		},
		Qt::QueuedConnection);
}

size_t WriteStream(char *data, size_t size, size_t count, void *user)
{
	auto *s = static_cast<StreamState *>(user);
	const size_t n = size * count;
	if (Stopped(s))
		return 0;
	if (s->status == 0)
		curl_easy_getinfo(s->curl, CURLINFO_RESPONSE_CODE, &s->status);
	if (s->status < 200 || s->status >= 300) {
		if (s->errorBody.size() < 65536)
			s->errorBody.append(data, (qsizetype)n);
		return n;
	}
	/* Cut the array into its top-level objects */
	for (size_t i = 0; i < n; i++) {
		const char c = data[i];
		if (s->depth == 0) {
			if (c == '{') {
				s->depth = 1;
				s->current = "{";
			}
			continue;
		}
		s->current.append(c);
		if (s->inString) {
			if (s->escape)
				s->escape = false;
			else if (c == '\\')
				s->escape = true;
			else if (c == '"')
				s->inString = false;
		} else if (c == '"') {
			s->inString = true;
		} else if (c == '{') {
			s->depth++;
		} else if (c == '}' && --s->depth == 0) {
			Deliver(s, s->current);
			s->current.clear();
		}
	}
	return n;
}

int StreamProgress(void *user, curl_off_t, curl_off_t, curl_off_t, curl_off_t)
{
	return Stopped(static_cast<StreamState *>(user)) ? 1 : 0;
}

} // namespace

StreamHandle Stream(const HttpRequest &request, QObject *context, std::function<void(const QByteArray &)> onObject,
		    std::function<void(const HttpResponse &)> done)
{
	StreamHandle cancel = std::make_shared<std::atomic<bool>>(false);
	if (shuttingDown)
		return cancel;
	QPointer<QObject> guard(context);
	activeStreams++;
	std::thread([request, cancel, guard, onObject, done]() {
		StreamState state;
		state.cancel = cancel;
		state.guard = guard;
		state.onObject = onObject;
		HttpResponse response;
		CURL *curl = curl_easy_init();
		if (curl) {
			state.curl = curl;
			const QByteArray url = request.url.toUtf8();
			curl_easy_setopt(curl, CURLOPT_URL, url.constData());
			curl_slist *headers = nullptr;
			for (const auto &h : request.headers)
				headers = curl_slist_append(headers, (h.first + ": " + h.second).constData());
			headers = curl_slist_append(headers, "Accept: application/json");
			curl_easy_setopt(curl, CURLOPT_HTTPHEADER, headers);
			curl_easy_setopt(curl, CURLOPT_USERAGENT, "DragonCast-OBS-Plugin/1.0");
			curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, WriteStream);
			curl_easy_setopt(curl, CURLOPT_WRITEDATA, &state);
			curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT, 10L);
			/* A connection that stays silent this long is treated as dead */
			curl_easy_setopt(curl, CURLOPT_LOW_SPEED_LIMIT, 1L);
			curl_easy_setopt(curl, CURLOPT_LOW_SPEED_TIME, 300L);
			curl_easy_setopt(curl, CURLOPT_NOSIGNAL, 1L);
			curl_easy_setopt(curl, CURLOPT_SSL_OPTIONS,
					 (long)(CURLSSLOPT_REVOKE_BEST_EFFORT | CURLSSLOPT_NATIVE_CA));
			curl_easy_setopt(curl, CURLOPT_NOPROGRESS, 0L);
			curl_easy_setopt(curl, CURLOPT_XFERINFOFUNCTION, StreamProgress);
			curl_easy_setopt(curl, CURLOPT_XFERINFODATA, &state);
			const CURLcode code = curl_easy_perform(curl);
			if (code != CURLE_OK)
				response.error = QString::fromUtf8(curl_easy_strerror(code));
			curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &response.status);
			curl_slist_free_all(headers);
			curl_easy_cleanup(curl);
		} else {
			response.error = QStringLiteral("curl_easy_init failed");
		}
		response.body = state.errorBody;
		if (!Stopped(&state))
			QMetaObject::invokeMethod(
				QCoreApplication::instance(),
				[guard, cancel, done, response]() {
					if (guard && done && !shuttingDown && !cancel->load())
						done(response);
				},
				Qt::QueuedConnection);
		activeStreams--;
	}).detach();
	return cancel;
}

QString Encode(const QString &value)
{
	return QString::fromLatin1(QUrl::toPercentEncoding(value));
}

QString Query(const QList<QPair<QString, QString>> &fields)
{
	QStringList parts;
	for (const auto &f : fields)
		parts.append(Encode(f.first) + QLatin1Char('=') + Encode(f.second));
	return parts.join(QLatin1Char('&'));
}

} // namespace Http
