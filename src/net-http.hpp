/*
DragonCast - multistreaming plugin for OBS Studio
Copyright (C) 2026 RedDragonNode

This program is free software; you can redistribute it and/or modify
it under the terms of the GNU General Public License as published by
the Free Software Foundation; either version 2 of the License, or
(at your option) any later version.
*/

#pragma once

#include <QByteArray>
#include <QJsonObject>
#include <QList>
#include <QObject>
#include <QPair>
#include <QString>

#include <atomic>
#include <functional>
#include <memory>

/* HTTPS through the libcurl OBS ships (Qt in OBS has no TLS backend) */
struct HttpRequest {
	QByteArray method = "GET";
	QString url;
	QList<QPair<QByteArray, QByteArray>> headers;
	QByteArray body;

	HttpRequest &Header(const QByteArray &name, const QByteArray &value)
	{
		headers.append({name, value});
		return *this;
	}
	HttpRequest &Bearer(const QString &token) { return Header("Authorization", "Bearer " + token.toUtf8()); }
	HttpRequest &Json(const QJsonObject &object);
	HttpRequest &Form(const QList<QPair<QString, QString>> &fields);
};

struct HttpResponse {
	long status = 0;
	QByteArray body;
	QString error;

	bool Ok() const { return status >= 200 && status < 300; }
	QJsonObject Json() const;
	/* Short reason for the log and the status line */
	QString ErrorText() const;
};

namespace Http {

void GlobalInit();
void Shutdown();

/* Blocking: only from a worker thread */
HttpResponse Send(const HttpRequest &request);

/* Runs on a worker thread, calls back on the Qt main thread while context lives */
void Async(const HttpRequest &request, QObject *context, std::function<void(const HttpResponse &)> done);

/* Long GET on its own thread for a streamed JSON array: each top-level object
 * reaches onObject, then done gets the end (body only on an HTTP error).
 * Set the returned flag to stop it; nothing is called back afterwards. */
using StreamHandle = std::shared_ptr<std::atomic<bool>>;
StreamHandle Stream(const HttpRequest &request, QObject *context, std::function<void(const QByteArray &)> onObject,
		    std::function<void(const HttpResponse &)> done);

QString Encode(const QString &value);
QString Query(const QList<QPair<QString, QString>> &fields);

} // namespace Http
