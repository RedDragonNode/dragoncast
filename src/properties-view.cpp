/*
DragonCast - multistreaming plugin for OBS Studio
Copyright (C) 2026 RedDragonNode

This program is free software; you can redistribute it and/or modify
it under the terms of the GNU General Public License as published by
the Free Software Foundation; either version 2 of the License, or
(at your option) any later version.
*/

#include "properties-view.hpp"

#include <obs-module.h>

#include <QCheckBox>
#include <QComboBox>
#include <QDoubleSpinBox>
#include <QFormLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QPlainTextEdit>
#include <QSpinBox>
#include <QStandardItemModel>
#include <QTimer>
#include <QVBoxLayout>

#include <cmath>

static QString Str(const char *s)
{
	return QString::fromUtf8(s ? s : "");
}

PropertiesView::PropertiesView(obs_properties_t *p, obs_data_t *s, QWidget *parent)
	: QWidget(parent),
	  props(p),
	  settings(s)
{
	obs_data_addref(settings);

	mainLayout = new QVBoxLayout(this);
	mainLayout->setContentsMargins(0, 0, 0, 0);

	if (props)
		obs_properties_apply_settings(props, settings);
	Rebuild();
}

PropertiesView::~PropertiesView()
{
	obs_properties_destroy(props);
	obs_data_release(settings);
}

void PropertiesView::ScheduleRebuild()
{
	if (rebuildPending)
		return;
	rebuildPending = true;
	QTimer::singleShot(0, this, [this]() {
		rebuildPending = false;
		Rebuild();
	});
}

void PropertiesView::Rebuild()
{
	if (content) {
		content->hide();
		content->deleteLater();
	}

	content = new QWidget(this);
	auto *form = new QFormLayout(content);
	form->setContentsMargins(0, 0, 0, 0);
	form->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
	if (props)
		AddProperties(props, form);
	mainLayout->addWidget(content);
	emit Rebuilt();
}

void PropertiesView::Changed(obs_property_t *p)
{
	if (obs_property_modified(p, settings))
		ScheduleRebuild();
}

void PropertiesView::AddProperties(obs_properties_t *group, QFormLayout *form)
{
	obs_property_t *p = obs_properties_first(group);
	while (p) {
		AddProperty(p, form);
		if (!obs_property_next(&p))
			break;
	}
}

void PropertiesView::AddProperty(obs_property_t *p, QFormLayout *form)
{
	if (!obs_property_visible(p))
		return;

	const char *name = obs_property_name(p);
	const QString desc = Str(obs_property_description(p));
	const QString tip = Str(obs_property_long_description(p));
	const bool enabled = obs_property_enabled(p);
	QWidget *parent = form->parentWidget();
	QWidget *widget = nullptr;
	QString label = desc;

	switch (obs_property_get_type(p)) {
	case OBS_PROPERTY_BOOL: {
		auto *check = new QCheckBox(desc, parent);
		check->setChecked(obs_data_get_bool(settings, name));
		connect(check, &QCheckBox::toggled, this, [this, p, name](bool on) {
			obs_data_set_bool(settings, name, on);
			Changed(p);
		});
		widget = check;
		label.clear();
		break;
	}
	case OBS_PROPERTY_INT: {
		auto *spin = new QSpinBox(parent);
		spin->setRange(obs_property_int_min(p), obs_property_int_max(p));
		spin->setSingleStep(std::max(1, obs_property_int_step(p)));
		spin->setSuffix(Str(obs_property_int_suffix(p)));
		spin->setValue((int)obs_data_get_int(settings, name));
		connect(spin, &QSpinBox::valueChanged, this, [this, p, name](int v) {
			obs_data_set_int(settings, name, v);
			Changed(p);
		});
		widget = spin;
		break;
	}
	case OBS_PROPERTY_FLOAT: {
		auto *spin = new QDoubleSpinBox(parent);
		const double step = obs_property_float_step(p);
		int decimals = 2;
		if (step > 0.0 && step < 1.0)
			decimals = std::min(6, (int)std::ceil(-std::log10(step)));
		spin->setDecimals(decimals);
		spin->setRange(obs_property_float_min(p), obs_property_float_max(p));
		spin->setSingleStep(step > 0.0 ? step : 0.1);
		spin->setSuffix(Str(obs_property_float_suffix(p)));
		spin->setValue(obs_data_get_double(settings, name));
		connect(spin, &QDoubleSpinBox::valueChanged, this, [this, p, name](double v) {
			obs_data_set_double(settings, name, v);
			Changed(p);
		});
		widget = spin;
		break;
	}
	case OBS_PROPERTY_TEXT: {
		const enum obs_text_type type = obs_property_text_type(p);
		if (type == OBS_TEXT_INFO) {
			auto *info = new QLabel(Str(obs_data_get_string(settings, name)), parent);
			if (info->text().isEmpty())
				info->setText(desc);
			info->setWordWrap(obs_property_text_info_word_wrap(p));
			widget = info;
		} else if (type == OBS_TEXT_MULTILINE) {
			auto *edit = new QPlainTextEdit(Str(obs_data_get_string(settings, name)), parent);
			edit->setMaximumHeight(80);
			connect(edit, &QPlainTextEdit::textChanged, this, [this, p, name, edit]() {
				obs_data_set_string(settings, name, edit->toPlainText().toUtf8().constData());
				Changed(p);
			});
			widget = edit;
		} else {
			auto *edit = new QLineEdit(Str(obs_data_get_string(settings, name)), parent);
			if (type == OBS_TEXT_PASSWORD)
				edit->setEchoMode(QLineEdit::Password);
			connect(edit, &QLineEdit::textEdited, this, [this, p, name](const QString &text) {
				obs_data_set_string(settings, name, text.toUtf8().constData());
				Changed(p);
			});
			widget = edit;
		}
		break;
	}
	case OBS_PROPERTY_LIST: {
		auto *combo = new QComboBox(parent);
		const enum obs_combo_format format = obs_property_list_format(p);
		const size_t count = obs_property_list_item_count(p);
		const bool editable = obs_property_list_type(p) == OBS_COMBO_TYPE_EDITABLE;
		combo->setEditable(editable);

		for (size_t i = 0; i < count; i++) {
			QVariant value;
			switch (format) {
			case OBS_COMBO_FORMAT_INT:
				value = (qlonglong)obs_property_list_item_int(p, i);
				break;
			case OBS_COMBO_FORMAT_FLOAT:
				value = obs_property_list_item_float(p, i);
				break;
			case OBS_COMBO_FORMAT_BOOL:
				value = obs_property_list_item_bool(p, i);
				break;
			default:
				value = Str(obs_property_list_item_string(p, i));
				break;
			}
			combo->addItem(Str(obs_property_list_item_name(p, i)), value);
			if (obs_property_list_item_disabled(p, i)) {
				if (auto *model = qobject_cast<QStandardItemModel *>(combo->model()))
					model->item((int)i)->setEnabled(false);
			}
		}

		QVariant current;
		switch (format) {
		case OBS_COMBO_FORMAT_INT:
			current = (qlonglong)obs_data_get_int(settings, name);
			break;
		case OBS_COMBO_FORMAT_FLOAT:
			current = obs_data_get_double(settings, name);
			break;
		case OBS_COMBO_FORMAT_BOOL:
			current = obs_data_get_bool(settings, name);
			break;
		default:
			current = Str(obs_data_get_string(settings, name));
			break;
		}

		int index = combo->findData(current);
		if (index < 0 && format == OBS_COMBO_FORMAT_STRING && editable) {
			combo->setEditText(current.toString());
		} else {
			combo->setCurrentIndex(index);
		}

		connect(combo, &QComboBox::currentIndexChanged, this, [this, p, name, format, combo](int i) {
			if (i < 0)
				return;
			const QVariant v = combo->itemData(i);
			switch (format) {
			case OBS_COMBO_FORMAT_INT:
				obs_data_set_int(settings, name, v.toLongLong());
				break;
			case OBS_COMBO_FORMAT_FLOAT:
				obs_data_set_double(settings, name, v.toDouble());
				break;
			case OBS_COMBO_FORMAT_BOOL:
				obs_data_set_bool(settings, name, v.toBool());
				break;
			default:
				obs_data_set_string(settings, name, v.toString().toUtf8().constData());
				break;
			}
			Changed(p);
		});
		if (editable && format == OBS_COMBO_FORMAT_STRING) {
			connect(combo, &QComboBox::editTextChanged, this, [this, p, name](const QString &text) {
				obs_data_set_string(settings, name, text.toUtf8().constData());
				Changed(p);
			});
		}
		widget = combo;
		break;
	}
	case OBS_PROPERTY_GROUP: {
		auto *box = new QGroupBox(desc, parent);
		obs_properties_t *content = obs_property_group_content(p);
		if (obs_property_group_type(p) == OBS_GROUP_CHECKABLE) {
			box->setCheckable(true);
			box->setChecked(obs_data_get_bool(settings, name));
			connect(box, &QGroupBox::toggled, this, [this, p, name](bool on) {
				obs_data_set_bool(settings, name, on);
				Changed(p);
			});
		}
		auto *groupForm = new QFormLayout(box);
		groupForm->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
		AddProperties(content, groupForm);
		box->setEnabled(enabled);
		form->addRow(box);
		return;
	}
	default:
		/* Buttons, paths, fonts, colors etc. are not used by encoders. */
		return;
	}

	widget->setEnabled(enabled);
	widget->setToolTip(tip);
	if (label.isEmpty())
		form->addRow(QString(), widget);
	else
		form->addRow(label, widget);
}
