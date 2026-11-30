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
#include <QObject>
#include <QString>

#include <atomic>
#include <deque>
#include <mutex>
#include <thread>

/* A text WebSocket client (wss) on its own thread, through libcurl.
 * Signals arrive on the thread the object lives in. */
class WebSocketClient : public QObject {
	Q_OBJECT

public:
	explicit WebSocketClient(QObject *parent = nullptr);
	~WebSocketClient() override;

	void Open(const QString &url);
	void Close();
	bool IsOpen() const { return running; }
	void Send(const QByteArray &text);

signals:
	void Connected();
	void TextReceived(const QByteArray &text);
	void Disconnected(const QString &reason);

private:
	void Run(QByteArray url, int gen);

	std::thread thread;
	std::atomic<bool> stop{false};
	std::atomic<bool> running{false};
	std::atomic<int> generation{0};
	std::mutex outboxMutex;
	std::deque<QByteArray> outbox;
};
