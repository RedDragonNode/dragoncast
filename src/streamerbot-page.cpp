/*
DragonCast - multistreaming plugin for OBS Studio
Copyright (C) 2026 RedDragonNode

This program is free software; you can redistribute it and/or modify
it under the terms of the GNU General Public License as published by
the Free Software Foundation; either version 2 of the License, or
(at your option) any later version.
*/

#include "streamerbot-page.hpp"
#include "accounts.hpp"
#include "streamerbot.hpp"

#include <obs-module.h>
#include <obs-frontend-api.h>

#include <QCheckBox>
#include <QFormLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QScrollArea>
#include <QSpinBox>
#include <QVBoxLayout>

static QString T(const char *key)
{
	return QString::fromUtf8(obs_module_text(key));
}

namespace {

/* Connection to a local Streamer.bot, per OBS profile */
class StreamerBotBox : public QGroupBox {
public:
	explicit StreamerBotBox(QWidget *parent) : QGroupBox(QStringLiteral("Streamer.bot"), parent)
	{
		auto *layout = new QVBoxLayout(this);
		auto *info = new QLabel(T("Sb.Info"), this);
		info->setWordWrap(true);
		info->setTextFormat(Qt::RichText);
		info->setOpenExternalLinks(true);
		layout->addWidget(info);

		enabled = new QCheckBox(T("Sb.Enable"), this);
		layout->addWidget(enabled);

		auto *form = new QFormLayout();
		host = new QLineEdit(this);
		host->setPlaceholderText(QStringLiteral("127.0.0.1"));
		port = new QSpinBox(this);
		port->setRange(1, 65535);
		endpoint = new QLineEdit(this);
		endpoint->setPlaceholderText(QStringLiteral("/"));
		password = new QLineEdit(this);
		password->setEchoMode(QLineEdit::Password);
		password->setPlaceholderText(T("Sb.PasswordHint"));
		form->addRow(T("Sb.Host"), host);
		form->addRow(T("Sb.Port"), port);
		form->addRow(T("Sb.Endpoint"), endpoint);
		form->addRow(T("Sb.Password"), password);
		layout->addLayout(form);

		auto *row = new QHBoxLayout();
		status = new QLabel(this);
		status->setWordWrap(true);
		auto *apply = new QPushButton(T("Sb.Apply"), this);
		row->addWidget(status, 1);
		row->addWidget(apply, 0, Qt::AlignTop);
		layout->addLayout(row);

		connect(apply, &QPushButton::clicked, this, [this]() {
			StreamerBotSettings settings;
			settings.enabled = enabled->isChecked();
			settings.host = host->text();
			settings.port = port->value();
			settings.endpoint = endpoint->text().isEmpty() ? QStringLiteral("/") : endpoint->text();
			settings.password = password->text();
			AccountManager::Instance()->SetStreamerBot(settings);
		});
		connect(enabled, &QCheckBox::toggled, this, [this]() { UpdateEnabled(); });
		/* Another profile: its own connection */
		connect(AccountManager::Instance(), &AccountManager::StreamerBotChanged, this, [this]() { Load(); });
		connect(StreamerBot::Instance(), &StreamerBot::StatusChanged, this, [this]() { UpdateStatus(); });
		Load();
	}

private:
	void Load()
	{
		const StreamerBotSettings s = AccountManager::Instance()->StreamerBot();
		enabled->setChecked(s.enabled);
		host->setText(s.host);
		port->setValue(s.port);
		endpoint->setText(s.endpoint);
		password->setText(s.password);
		UpdateEnabled();
		UpdateStatus();
	}

	void UpdateEnabled()
	{
		const bool on = enabled->isChecked();
		host->setEnabled(on);
		port->setEnabled(on);
		endpoint->setEnabled(on);
		password->setEnabled(on);
	}

	void UpdateStatus()
	{
		StreamerBot *sb = StreamerBot::Instance();
		const QString color = sb->Ready()    ? QStringLiteral("#2ecc71")
				      : sb->Active() ? QStringLiteral("#ff9f40")
						     : QStringLiteral("#777");
		status->setText(
			QStringLiteral("<span style=\"color:%1\">●</span> %2").arg(color, sb->Status().toHtmlEscaped()));
	}

	QCheckBox *enabled;
	QLineEdit *host;
	QSpinBox *port;
	QLineEdit *endpoint;
	QLineEdit *password;
	QLabel *status;
};

} // namespace

QWidget *CreateStreamerBotPage(QWidget *parent, QLabel *title)
{
	auto *page = new QWidget(parent);
	auto *outer = new QVBoxLayout(page);
	outer->setContentsMargins(0, 0, 0, 0);
	outer->addWidget(title);

	auto *hint = new QLabel(page);
	auto updateHint = [hint]() {
		char *profile = obs_frontend_get_current_profile();
		hint->setText(T("Sb.ProfileHint").arg(QString::fromUtf8(profile ? profile : "").toHtmlEscaped()));
		bfree(profile);
	};
	updateHint();
	/* The connection changes with the profile: the name follows */
	QObject::connect(AccountManager::Instance(), &AccountManager::StreamerBotChanged, hint, updateHint);
	hint->setWordWrap(true);
	outer->addWidget(hint);

	auto *scroll = new QScrollArea(page);
	scroll->setWidgetResizable(true);
	scroll->setFrameShape(QFrame::NoFrame);
	auto *inner = new QWidget(scroll);
	auto *layout = new QVBoxLayout(inner);
	layout->setContentsMargins(0, 0, 6, 0);
	layout->addWidget(new StreamerBotBox(inner));
	layout->addStretch(1);
	scroll->setWidget(inner);
	outer->addWidget(scroll, 1);
	return page;
}
