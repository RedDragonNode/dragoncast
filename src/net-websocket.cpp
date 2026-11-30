/*
DragonCast - multistreaming plugin for OBS Studio
Copyright (C) 2026 RedDragonNode

This program is free software; you can redistribute it and/or modify
it under the terms of the GNU General Public License as published by
the Free Software Foundation; either version 2 of the License, or
(at your option) any later version.
*/

#include "net-websocket.hpp"

#include <curl/curl.h>

#include <functional>

#ifdef _WIN32
#include <winsock2.h>
#else
#include <sys/select.h>
#endif

WebSocketClient::WebSocketClient(QObject *parent) : QObject(parent) {}

WebSocketClient::~WebSocketClient()
{
	stop = true;
	if (thread.joinable())
		thread.join();
}

void WebSocketClient::Open(const QString &url)
{
	Close();
	stop = false;
	running = true;
	thread = std::thread(&WebSocketClient::Run, this, url.toUtf8(), ++generation);
}

void WebSocketClient::Close()
{
	stop = true;
	if (thread.joinable())
		thread.join();
	running = false;
	/* Events of the closed connection are dropped */
	++generation;
	std::lock_guard<std::mutex> lock(outboxMutex);
	outbox.clear();
}

void WebSocketClient::Send(const QByteArray &text)
{
	std::lock_guard<std::mutex> lock(outboxMutex);
	outbox.push_back(text);
}

static bool WaitReadable(curl_socket_t sock, int ms)
{
	fd_set readSet;
	FD_ZERO(&readSet);
	FD_SET(sock, &readSet);
	timeval tv;
	tv.tv_sec = ms / 1000;
	tv.tv_usec = (ms % 1000) * 1000;
	return select((int)sock + 1, &readSet, nullptr, nullptr, &tv) > 0;
}

void WebSocketClient::Run(QByteArray url, int gen)
{
	auto post = [this, gen](std::function<void()> fn) {
		QMetaObject::invokeMethod(
			this,
			[this, gen, fn]() {
				if (gen == generation)
					fn();
			},
			Qt::QueuedConnection);
	};

	CURL *curl = curl_easy_init();
	QString reason;
	if (!curl) {
		reason = QStringLiteral("curl_easy_init failed");
	} else {
		curl_easy_setopt(curl, CURLOPT_URL, url.constData());
		curl_easy_setopt(curl, CURLOPT_CONNECT_ONLY, 2L);
		curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT, 10L);
		curl_easy_setopt(curl, CURLOPT_NOSIGNAL, 1L);
		curl_easy_setopt(curl, CURLOPT_USERAGENT, "DragonCast-OBS-Plugin/1.0");
		curl_easy_setopt(curl, CURLOPT_SSL_OPTIONS,
				 (long)(CURLSSLOPT_REVOKE_BEST_EFFORT | CURLSSLOPT_NATIVE_CA));

		const CURLcode code = curl_easy_perform(curl);
		if (code != CURLE_OK) {
			reason = QString::fromUtf8(curl_easy_strerror(code));
		} else {
			post([this]() { emit Connected(); });

			curl_socket_t sock = CURL_SOCKET_BAD;
			curl_easy_getinfo(curl, CURLINFO_ACTIVESOCKET, &sock);
			QByteArray message;
			char buffer[16384];

			while (!stop) {
				/* Outgoing */
				std::deque<QByteArray> pending;
				{
					std::lock_guard<std::mutex> lock(outboxMutex);
					pending.swap(outbox);
				}
				for (const QByteArray &text : pending) {
					size_t offset = 0;
					while (offset < (size_t)text.size() && !stop) {
						size_t sent = 0;
						const CURLcode sc = curl_ws_send(curl, text.constData() + offset,
										 (size_t)text.size() - offset, &sent, 0,
										 CURLWS_TEXT);
						if (sc == CURLE_AGAIN)
							continue;
						if (sc != CURLE_OK) {
							reason = QString::fromUtf8(curl_easy_strerror(sc));
							stop = true;
							break;
						}
						offset += sent;
					}
				}
				if (stop)
					break;

				if (sock != CURL_SOCKET_BAD && !WaitReadable(sock, 200))
					continue;

				/* Incoming: read until nothing is left */
				for (;;) {
					size_t received = 0;
					const curl_ws_frame *meta = nullptr;
					const CURLcode rc =
						curl_ws_recv(curl, buffer, sizeof(buffer), &received, &meta);
					if (rc == CURLE_AGAIN)
						break;
					if (rc != CURLE_OK) {
						reason = QString::fromUtf8(curl_easy_strerror(rc));
						stop = true;
						break;
					}
					if (!meta)
						break;
					if (meta->flags & CURLWS_CLOSE) {
						reason = QStringLiteral("closed by server");
						stop = true;
						break;
					}
					if (meta->flags & (CURLWS_PING | CURLWS_PONG))
						continue;
					message.append(buffer, (qsizetype)received);
					if (meta->bytesleft == 0 && !(meta->flags & CURLWS_CONT)) {
						const QByteArray text = message;
						message.clear();
						post([this, text]() { emit TextReceived(text); });
					}
				}
			}
		}
		curl_easy_cleanup(curl);
	}

	running = false;
	post([this, reason]() { emit Disconnected(reason); });
}
