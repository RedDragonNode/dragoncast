/*
DragonCast - multistreaming plugin for OBS Studio
Copyright (C) 2026 RedDragonNode

This program is free software; you can redistribute it and/or modify
it under the terms of the GNU General Public License as published by
the Free Software Foundation; either version 2 of the License, or
(at your option) any later version.
*/

#include "target-dialog.hpp"
#include "properties-view.hpp"
#include "canvas-manager.hpp"

#include <obs-module.h>
#include <obs-frontend-api.h>
#include <util/config-file.h>

#include <cstring>

#include <QCheckBox>
#include <QComboBox>
#include <QDesktopServices>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QGridLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QLayout>
#include <QLineEdit>
#include <QMessageBox>
#include <QPushButton>
#include <QRegularExpression>
#include <QDir>
#include <QFileDialog>
#include <QScreen>
#include <QStandardPaths>
#include <QTabWidget>
#include <QScrollArea>
#include <QScrollBar>
#include <QShowEvent>
#include <QTimer>

#include <algorithm>
#include <QUrl>
#include <QVBoxLayout>

static QString T(const char *key)
{
	return QString::fromUtf8(obs_module_text(key));
}

static QString Str(const char *s)
{
	return QString::fromUtf8(s ? s : "");
}

TargetDialog::TargetDialog(const TargetConfig &cfg, bool isNew, QWidget *parent)
	: QDialog(parent),
	  config(cfg),
	  newTarget(isNew)
{
	const bool isRecord = config.IsRecord();
	if (isRecord)
		setWindowTitle(isNew ? T("Dialog.RecordAdd") : T("Dialog.RecordEdit"));
	else
		setWindowTitle(isNew ? T("Dialog.TitleAdd") : T("Dialog.TitleEdit"));
	setMinimumWidth(520);

	auto *outer = new QVBoxLayout(this);
	tabs = new QTabWidget(this);
	outer->addWidget(tabs, 1);

	/* Stream: platform, encoder, audio. Recording: file, encoder, audio. */
	if (isRecord)
		BuildRecordSection(AddTab(T("Tab.Recording")));
	else
		BuildStreamSection(AddTab(T("Tab.Platform")));
	QVBoxLayout *encoderLayout = AddTab(T("Tab.Encoder"));
	QVBoxLayout *audioLayout = AddTab(T("Tab.Audio"));
	BuildOutputSection(encoderLayout, audioLayout);
	for (QScrollArea *page : tabScrolls)
		static_cast<QVBoxLayout *>(page->widget()->layout())->addStretch(1);

	scroll = tabScrolls.first();
	connect(tabs, &QTabWidget::currentChanged, this, [this](int index) {
		if (index >= 0 && index < tabScrolls.size())
			scroll = tabScrolls[index];
		ScheduleAdjustSize(true);
	});

	auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
	outer->addWidget(buttons);
	connect(buttons, &QDialogButtonBox::accepted, this, &TargetDialog::accept);
	connect(buttons, &QDialogButtonBox::rejected, this, &TargetDialog::reject);
}

QVBoxLayout *TargetDialog::AddTab(const QString &title)
{
	auto *page = new QScrollArea(tabs);
	page->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
	page->setWidgetResizable(true);
	page->setFrameShape(QFrame::NoFrame);
	auto *content = new QWidget(page);
	auto *layout = new QVBoxLayout(content);
	layout->setContentsMargins(8, 8, 8, 8);
	page->setWidget(content);
	tabs->addTab(page, title);
	tabScrolls.append(page);
	return layout;
}

TargetDialog::~TargetDialog()
{
	obs_properties_destroy(serviceProps);
	obs_data_release(commonSettings);
}

/* ------------------------------------------------------------------------- */
/* Stream: same structure as OBS Settings -> Stream                          */

/* Kick is not in OBS' service list: a custom RTMPS server marked as Kick.
 * All Kick channels stream to the same server, only the key differs. */
static const QString KickServiceId = QStringLiteral("dragoncast_kick");

void TargetDialog::BuildStreamSection(QVBoxLayout *layout)
{
	auto *box = new QWidget(this);
	streamForm = new QFormLayout(box);
	streamForm->setContentsMargins(0, 0, 0, 0);
	streamForm->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
	layout->addWidget(box);

	const bool isRtmpCustom = config.serviceType == QStringLiteral("rtmp_custom");
	const bool isKick = isRtmpCustom && IsKickTarget(config.serviceSettings);
	const bool isCustom = isRtmpCustom && !isKick;

	nameEdit = new QLineEdit(config.name, box);
	streamForm->addRow(T("Field.Name"), nameEdit);

	/* Service list from OBS' rtmp-services plugin (services.json) */
	commonSettings = obs_data_create();
	if (!isRtmpCustom)
		obs_data_apply(commonSettings, config.serviceSettings);
	obs_data_set_bool(commonSettings, "show_all", true);

	serviceCombo = new QComboBox(box);
	serviceCombo->addItem(T("Service.Custom"), QString());

	serviceProps = obs_get_service_properties("rtmp_common");
	if (serviceProps) {
		obs_property_modified(obs_properties_get(serviceProps, "show_all"), commonSettings);
		obs_property_t *list = obs_properties_get(serviceProps, "service");
		const size_t count = obs_property_list_item_count(list);
		for (size_t i = 0; i < count; i++) {
			if (obs_property_list_item_disabled(list, i))
				continue;
			serviceCombo->addItem(Str(obs_property_list_item_name(list, i)),
					      Str(obs_property_list_item_string(list, i)));
		}
	}
	/* Kick after YouTube, among the big platforms */
	int kickAt = 1;
	for (int i = 1; i < serviceCombo->count(); i++)
		if (serviceCombo->itemText(i).startsWith(QStringLiteral("YouTube"), Qt::CaseInsensitive))
			kickAt = i + 1;
	serviceCombo->insertItem(kickAt, QStringLiteral("Kick"), KickServiceId);
	serviceCombo->setMaxVisibleItems(20);
	streamForm->addRow(T("Field.Service"), serviceCombo);

	serverCombo = new QComboBox(box);
	streamForm->addRow(T("Field.Server"), serverCombo);

	serverEdit = new QLineEdit(box);
	serverEdit->setPlaceholderText(QStringLiteral("rtmp://live.example.com/app"));
	if (isRtmpCustom)
		serverEdit->setText(Str(obs_data_get_string(config.serviceSettings, "server")));
	streamForm->addRow(T("Field.Server"), serverEdit);

	urlHint = new QLabel(box);
	urlHint->setWordWrap(true);
	urlHint->setStyleSheet(QStringLiteral("color: gray;"));
	streamForm->addRow(QString(), urlHint);

	auto *keyRow = new QHBoxLayout();
	keyEdit = new QLineEdit(Str(obs_data_get_string(config.serviceSettings, "key")), box);
	keyEdit->setEchoMode(QLineEdit::Password);
	showKey = new QCheckBox(T("Field.ShowKey"), box);
	keyLink = new QPushButton(T("Field.GetKey"), box);
	keyRow->addWidget(keyEdit, 1);
	keyRow->addWidget(showKey);
	keyRow->addWidget(keyLink);
	streamForm->addRow(T("Field.Key"), keyRow);

	useAuth = new QCheckBox(T("Field.UseAuth"), box);
	username = new QLineEdit(box);
	password = new QLineEdit(box);
	password->setEchoMode(QLineEdit::Password);
	if (isCustom) {
		useAuth->setChecked(obs_data_get_bool(config.serviceSettings, "use_auth"));
		username->setText(Str(obs_data_get_string(config.serviceSettings, "username")));
		password->setText(Str(obs_data_get_string(config.serviceSettings, "password")));
	}
	streamForm->addRow(QString(), useAuth);
	streamForm->addRow(T("Field.Username"), username);
	streamForm->addRow(T("Field.Password"), password);

	autoStart = new QCheckBox(T("Field.AutoStart"), box);
	autoStart->setChecked(config.autoStart);
	streamForm->addRow(QString(), autoStart);

	/* Select the saved service */
	int index = 0;
	if (isKick) {
		index = serviceCombo->findData(KickServiceId);
	} else if (!isCustom) {
		index = serviceCombo->findData(Str(obs_data_get_string(commonSettings, "service")));
		if (index < 0)
			index = serviceCombo->count() > 1 ? 1 : 0;
	}
	serviceCombo->setCurrentIndex(index);
	/* Opening keeps the saved name; only a later change of service renames */
	lastAutoName.clear();
	ServiceChanged();
	/* A new target follows the service until the user types a name; an
	 * existing one only while it still carries its service's name */
	lastAutoName = newTarget ? config.name : serviceCombo->currentText();

	connect(serviceCombo, &QComboBox::currentIndexChanged, this, [this](int) { ServiceChanged(); });
	connect(serverEdit, &QLineEdit::textChanged, this, [this](const QString &) { UpdateUrlHint(); });
	connect(useAuth, &QCheckBox::toggled, this, [this](bool) { UpdateServiceRows(); });
	connect(showKey, &QCheckBox::toggled, this,
		[this](bool on) { keyEdit->setEchoMode(on ? QLineEdit::Normal : QLineEdit::Password); });
	connect(keyLink, &QPushButton::clicked, this, [this]() {
		if (IsKickService()) {
			QDesktopServices::openUrl(QUrl(QStringLiteral("https://dashboard.kick.com")));
			return;
		}
		const QString link = Str(obs_data_get_string(commonSettings, "stream_key_link"));
		if (!link.isEmpty())
			QDesktopServices::openUrl(QUrl(link));
	});
}

bool TargetDialog::IsCustomService() const
{
	return serviceCombo->currentData().toString().isEmpty();
}

bool TargetDialog::IsKickService() const
{
	return serviceCombo->currentData().toString() == KickServiceId;
}

void TargetDialog::ServiceChanged()
{
	serverCombo->clear();

	if (IsKickService()) {
		serverCombo->addItem(T("Kick.Server"), QString::fromLatin1(KickServer));
		if (nameEdit->text().trimmed().isEmpty() || nameEdit->text() == lastAutoName) {
			nameEdit->setText(serviceCombo->currentText());
			lastAutoName = nameEdit->text();
		}
	} else if (!IsCustomService() && serviceProps) {
		const QString serviceName = serviceCombo->currentData().toString();
		const QString savedServer = Str(obs_data_get_string(commonSettings, "server"));
		const QString previousService = Str(obs_data_get_string(commonSettings, "service"));

		obs_data_erase(commonSettings, "stream_key_link");
		obs_data_erase(commonSettings, "more_info_link");
		obs_data_erase(commonSettings, "protocol");
		obs_data_set_string(commonSettings, "service", serviceName.toUtf8().constData());
		obs_property_modified(obs_properties_get(serviceProps, "service"), commonSettings);

		obs_property_t *servers = obs_properties_get(serviceProps, "server");
		const size_t count = obs_property_list_item_count(servers);
		for (size_t i = 0; i < count; i++) {
			if (obs_property_list_item_disabled(servers, i))
				continue;
			serverCombo->addItem(Str(obs_property_list_item_name(servers, i)),
					     Str(obs_property_list_item_string(servers, i)));
		}

		int idx = previousService == serviceName ? serverCombo->findData(savedServer) : -1;
		serverCombo->setCurrentIndex(idx >= 0 ? idx : 0);

		/* Name follows the service as long as the user did not type an own name */
		if (nameEdit->text().trimmed().isEmpty() || nameEdit->text() == lastAutoName) {
			nameEdit->setText(serviceCombo->currentText());
			lastAutoName = nameEdit->text();
		}
	}

	UpdateServiceRows();
	UpdateUrlHint();
}

void TargetDialog::UpdateServiceRows()
{
	const bool custom = IsCustomService();
	const bool kick = IsKickService();
	streamForm->setRowVisible(serverCombo, !custom);
	streamForm->setRowVisible(serverEdit, custom);
	streamForm->setRowVisible(urlHint, custom);
	streamForm->setRowVisible(useAuth, custom);
	streamForm->setRowVisible(username, custom && useAuth->isChecked());
	streamForm->setRowVisible(password, custom && useAuth->isChecked());
	keyLink->setVisible(kick || (!custom && *obs_data_get_string(commonSettings, "stream_key_link")));
}

void TargetDialog::UpdateUrlHint()
{
	const QString url = serverEdit->text().trimmed();
	if (url.startsWith(QStringLiteral("srt://"), Qt::CaseInsensitive))
		urlHint->setText(T("Hint.Srt"));
	else
		urlHint->setText(T("Hint.Url"));
}

/* ------------------------------------------------------------------------- */
/* Output: same structure as OBS Settings -> Output (Advanced) -> Streaming  */

void TargetDialog::BuildOutputSection(QVBoxLayout *layout, QVBoxLayout *audioLayout)
{
	auto *box = new QWidget(this);
	auto *boxLayout = new QVBoxLayout(box);
	boxLayout->setContentsMargins(0, 0, 0, 0);
	layout->addWidget(box);

	auto *modeForm = new QFormLayout();
	modeForm->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
	canvasCombo = new QComboBox(box);
	canvasCombo->addItem(T("Canvas.Main"), QString());
	for (const CanvasInfo &info : CanvasManager::Instance()->Canvases())
		canvasCombo->addItem(QStringLiteral("%1 (%2x%3)")
					     .arg(CanvasManager::Instance()->CanvasName(info.uuid))
					     .arg(info.width)
					     .arg(info.height),
				     info.uuid);
	int canvasIndex = canvasCombo->findData(config.canvasUuid);
	if (canvasIndex < 0 && !config.canvasUuid.isEmpty()) {
		canvasCombo->addItem(T("Canvas.Missing"), config.canvasUuid);
		canvasIndex = canvasCombo->count() - 1;
	}
	canvasCombo->setCurrentIndex(std::max(0, canvasIndex));
	modeForm->addRow(T("Canvas.Field"), canvasCombo);

	encoderMode = new QComboBox(box);
	encoderMode->addItem(T("Encoder.Shared"));
	encoderMode->addItem(T("Encoder.Custom"));
	encoderMode->setCurrentIndex(config.customEncoder ? 1 : 0);
	modeForm->addRow(T("Field.EncoderMode"), encoderMode);
	canvasSharedNote = new QLabel(T("Hint.CanvasShared"), box);
	canvasSharedNote->setWordWrap(true);
	modeForm->addRow(QString(), canvasSharedNote);
	boxLayout->addLayout(modeForm);

	customGroup = new QWidget(box);
	auto *customLayout = new QVBoxLayout(customGroup);
	customLayout->setContentsMargins(0, 0, 0, 0);
	boxLayout->addWidget(customGroup);

	auto *form = new QFormLayout();
	form->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
	customLayout->addLayout(form);

	videoEncoder = new QComboBox(customGroup);
	audioEncoder = new QComboBox(customGroup);
	const char *id = nullptr;
	for (size_t i = 0; obs_enum_encoder_types(i, &id); i++) {
		const uint32_t caps = obs_get_encoder_caps(id);
		if (caps & (OBS_ENCODER_CAP_DEPRECATED | OBS_ENCODER_CAP_INTERNAL))
			continue;
		const char *display = obs_encoder_get_display_name(id);
		const QString text = Str(display ? display : id);
		if (obs_get_encoder_type(id) == OBS_ENCODER_VIDEO)
			videoEncoder->addItem(text, Str(id));
		else if (obs_get_encoder_type(id) == OBS_ENCODER_AUDIO)
			audioEncoder->addItem(text, Str(id));
	}
	int idx = videoEncoder->findData(config.videoEncoder);
	if (idx < 0)
		idx = videoEncoder->findData(QStringLiteral("obs_x264"));
	videoEncoder->setCurrentIndex(idx < 0 ? 0 : idx);
	idx = audioEncoder->findData(config.audioEncoder);
	if (idx < 0)
		idx = audioEncoder->findData(QStringLiteral("ffmpeg_aac"));
	audioEncoder->setCurrentIndex(idx < 0 ? 0 : idx);

	form->addRow(T("Field.VideoEncoder"), videoEncoder);

	auto *resRow = new QHBoxLayout();
	rescale = new QCheckBox(T("Field.Rescale"), customGroup);
	rescale->setChecked(config.rescale);
	resolution = new QComboBox(customGroup);
	resolution->setEditable(true);
	for (const char *r : {"3840x2160", "2560x1440", "1920x1080", "1600x900", "1280x720", "1152x648", "1024x576",
			      "960x540", "852x480", "640x360"})
		resolution->addItem(QString::fromLatin1(r));
	resolution->setEditText(QStringLiteral("%1x%2").arg(config.width).arg(config.height));
	resRow->addWidget(rescale);
	resRow->addWidget(resolution, 1);
	form->addRow(QString(), resRow);

	videoBox = new QGroupBox(T("Group.VideoEncoderSettings"), customGroup);
	videoBoxLayout = new QVBoxLayout(videoBox);
	customLayout->addWidget(videoBox);

	/* Audio tab */
	audioSharedNote = new QLabel(T("Hint.AudioShared"), this);
	audioSharedNote->setWordWrap(true);
	audioLayout->addWidget(audioSharedNote);

	audioCustom = new QWidget(this);
	auto *audioCustomLayout = new QVBoxLayout(audioCustom);
	audioCustomLayout->setContentsMargins(0, 0, 0, 0);
	audioLayout->addWidget(audioCustom);

	auto *audioForm = new QFormLayout();
	audioForm->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
	if (config.IsRecord()) {
		BuildRecordTracks(audioForm, audioCustom);
	} else {
		audioTrack = new QComboBox(audioCustom);
		for (int i = 1; i <= MAX_AUDIO_MIXES; i++)
			audioTrack->addItem(QString::number(i), i);
		audioTrack->setCurrentIndex(config.audioTrack - 1);
		audioForm->addRow(T("Field.AudioTrack"), audioTrack);
	}
	audioEncoder->setParent(audioCustom);
	audioForm->addRow(T("Field.AudioEncoder"), audioEncoder);
	audioCustomLayout->addLayout(audioForm);

	audioBox = new QGroupBox(T("Group.AudioEncoderSettings"), audioCustom);
	audioBoxLayout = new QVBoxLayout(audioBox);
	audioCustomLayout->addWidget(audioBox);

	VideoEncoderChanged();
	AudioEncoderChanged();
	UpdateEncoderFields();

	connect(encoderMode, &QComboBox::currentIndexChanged, this, [this](int) { UpdateEncoderFields(); });
	connect(canvasCombo, &QComboBox::currentIndexChanged, this, [this](int) { UpdateEncoderFields(); });
	connect(videoEncoder, &QComboBox::currentIndexChanged, this, [this](int) { VideoEncoderChanged(); });
	connect(audioEncoder, &QComboBox::currentIndexChanged, this, [this](int) { AudioEncoderChanged(); });
	connect(rescale, &QCheckBox::toggled, resolution, &QWidget::setEnabled);
	resolution->setEnabled(config.rescale);
}

/* ------------------------------------------------------------------------- */
/* Recording: same structure as OBS Settings -> Output (Advanced) -> Recording */

static void ObsRecordingDefaults(QString &path, QString &format)
{
	config_t *profile = obs_frontend_get_profile_config();
	if (profile) {
		const char *mode = config_get_string(profile, "Output", "Mode");
		const bool advanced = mode && strcmp(mode, "Advanced") == 0;
		path = Str(config_get_string(profile, advanced ? "AdvOut" : "SimpleOutput",
					     advanced ? "RecFilePath" : "FilePath"));
		format = Str(config_get_string(profile, advanced ? "AdvOut" : "SimpleOutput", "RecFormat2"));
	}
	if (path.isEmpty())
		path = QStandardPaths::writableLocation(QStandardPaths::MoviesLocation);
	if (format.isEmpty())
		format = QStringLiteral("mkv");
}

/* Recording tracks: every audio source of the mixer can get its own track,
 * named like the source; the OBS mixer tracks 1-6 are there as well */
void TargetDialog::BuildRecordTracks(QFormLayout *form, QWidget *parent)
{
	struct Entry {
		QString uuid;
		QString name;
	};
	QList<Entry> sources;
	obs_enum_sources(
		[](void *param, obs_source_t *source) {
			if (obs_source_get_output_flags(source) & OBS_SOURCE_AUDIO)
				static_cast<QList<Entry> *>(param)->append(
					{Str(obs_source_get_uuid(source)), Str(obs_source_get_name(source))});
			return true;
		},
		&sources);
	std::sort(sources.begin(), sources.end(),
		  [](const Entry &a, const Entry &b) { return QString::localeAwareCompare(a.name, b.name) < 0; });
	/* Selected sources that are gone (other scene collection) stay visible */
	for (const QString &uuid : config.audioSources) {
		bool found = false;
		for (const Entry &e : sources)
			found = found || e.uuid == uuid;
		if (!found)
			sources.append({uuid, T("Track.MissingSource")});
	}

	auto *sourceBox = new QWidget(parent);
	auto *sourceGrid = new QGridLayout(sourceBox);
	sourceGrid->setContentsMargins(0, 0, 0, 0);
	for (int i = 0; i < sources.size(); i++) {
		auto *check = new QCheckBox(sources[i].name, sourceBox);
		check->setProperty("uuid", sources[i].uuid);
		check->setChecked(config.audioSources.contains(sources[i].uuid));
		sourceGrid->addWidget(check, i / 2, i % 2);
		sourceChecks.append(check);
	}
	if (sources.isEmpty())
		sourceGrid->addWidget(new QLabel(T("Track.NoSources"), sourceBox), 0, 0);
	form->addRow(T("Field.SourceTracks"), sourceBox);

	config_t *profile = obs_frontend_get_profile_config();
	auto *trackBox = new QWidget(parent);
	auto *trackGrid = new QGridLayout(trackBox);
	trackGrid->setContentsMargins(0, 0, 0, 0);
	for (int i = 0; i < MAX_AUDIO_MIXES; i++) {
		const QByteArray key = "Track" + QByteArray::number(i + 1) + "Name";
		const QString name = profile ? Str(config_get_string(profile, "AdvOut", key.constData())) : QString();
		auto *check = new QCheckBox(name.isEmpty() ? T("Track.Default").arg(i + 1)
							   : QStringLiteral("%1 (%2)").arg(i + 1).arg(name),
					    trackBox);
		check->setChecked(config.audioTracks & (1 << i));
		trackGrid->addWidget(check, i / 3, i % 3);
		trackChecks.append(check);
	}
	form->addRow(T("Field.AudioTracks"), trackBox);

	auto *hint = new QLabel(T("Hint.SourceTracks"), parent);
	hint->setWordWrap(true);
	hint->setProperty("class", QStringLiteral("text-muted"));
	form->addRow(QString(), hint);
}

int TargetDialog::CheckedTrackCount() const
{
	int count = 0;
	for (QCheckBox *check : trackChecks)
		count += check->isChecked() ? 1 : 0;
	for (QCheckBox *check : sourceChecks)
		count += check->isChecked() ? 1 : 0;
	return count;
}

void TargetDialog::BuildRecordSection(QVBoxLayout *layout)
{
	QString defaultPath, defaultFormat;
	ObsRecordingDefaults(defaultPath, defaultFormat);
	const bool isNew = config.recordPath.isEmpty();

	auto *box = new QWidget(this);
	auto *form = new QFormLayout(box);
	form->setContentsMargins(0, 0, 0, 0);
	form->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
	layout->addWidget(box);

	nameEdit = new QLineEdit(config.name, box);
	form->addRow(T("Field.Name"), nameEdit);

	auto *pathRow = new QHBoxLayout();
	recordPath = new QLineEdit(isNew ? defaultPath : config.recordPath, box);
	auto *browse = new QPushButton(T("Field.Browse"), box);
	pathRow->addWidget(recordPath, 1);
	pathRow->addWidget(browse);
	form->addRow(T("Field.RecordPath"), pathRow);

	recordNoSpace = new QCheckBox(T("Field.NoSpace"), box);
	recordNoSpace->setChecked(config.recordNoSpace);
	form->addRow(QString(), recordNoSpace);

	recordFormat = new QComboBox(box);
	const struct {
		const char *id;
		const char *text;
	} formats[] = {
		{"hybrid_mp4", "Format.HybridMp4"},
		{"mkv", "Format.Mkv"},
		{"mp4", "Format.Mp4"},
		{"fragmented_mp4", "Format.FragMp4"},
		{"mov", "Format.Mov"},
		{"fragmented_mov", "Format.FragMov"},
		{"flv", "Format.Flv"},
		{"mpegts", "Format.Ts"},
	};
	for (const auto &f : formats)
		recordFormat->addItem(T(f.text), QString::fromLatin1(f.id));
	int idx = recordFormat->findData(isNew ? defaultFormat : config.recordFormat);
	recordFormat->setCurrentIndex(idx >= 0 ? idx : recordFormat->findData(QStringLiteral("mkv")));
	form->addRow(T("Field.RecordFormat"), recordFormat);

	recordFilename = new QLineEdit(config.recordFilenameFormat, box);
	recordFilename->setToolTip(T("Hint.FilenameFormat"));
	form->addRow(T("Field.FilenameFormat"), recordFilename);

	recordMuxer = new QLineEdit(config.recordMuxerSettings, box);
	form->addRow(T("Field.MuxerSettings"), recordMuxer);

	autoStart = new QCheckBox(T("Field.AutoRecord"), box);
	autoStart->setChecked(config.autoStart);
	form->addRow(QString(), autoStart);

	connect(browse, &QPushButton::clicked, this, [this]() {
		const QString dir = QFileDialog::getExistingDirectory(this, T("Field.RecordPath"), recordPath->text());
		if (!dir.isEmpty())
			recordPath->setText(QDir::toNativeSeparators(dir));
	});
}

static PropertiesView *MakeEncoderView(const QString &id, const QString &savedId, obs_data_t *saved, QWidget *parent)
{
	const QByteArray encId = id.toUtf8();
	obs_data_t *settings = obs_encoder_defaults(encId.constData());
	if (!settings)
		settings = obs_data_create();
	if (id == savedId)
		obs_data_apply(settings, saved);

	auto *view = new PropertiesView(obs_get_encoder_properties(encId.constData()), settings, parent);
	obs_data_release(settings);
	return view;
}

void TargetDialog::VideoEncoderChanged()
{
	if (videoView) {
		/* Keep what the user changed when switching back to the same encoder */
		if (videoView->property("encoderId").toString() == config.videoEncoder)
			obs_data_apply(config.videoSettings, videoView->Settings());
		delete videoView;
	}
	const QString id = videoEncoder->currentData().toString();
	videoView = MakeEncoderView(id, config.videoEncoder, config.videoSettings, videoBox);
	videoView->setProperty("encoderId", id);
	videoBoxLayout->addWidget(videoView);
	connect(videoView, &PropertiesView::Rebuilt, this, [this]() { ScheduleAdjustSize(false); });
	ScheduleAdjustSize(false);
}

void TargetDialog::AudioEncoderChanged()
{
	if (audioView) {
		if (audioView->property("encoderId").toString() == config.audioEncoder)
			obs_data_apply(config.audioSettings, audioView->Settings());
		delete audioView;
	}
	const QString id = audioEncoder->currentData().toString();
	audioView = MakeEncoderView(id, config.audioEncoder, config.audioSettings, audioBox);
	audioView->setProperty("encoderId", id);
	audioBoxLayout->addWidget(audioView);
	connect(audioView, &PropertiesView::Rebuilt, this, [this]() { ScheduleAdjustSize(false); });
	ScheduleAdjustSize(false);
}

void TargetDialog::UpdateEncoderFields()
{
	/* On an extra canvas "shared" means: one encoder for all destinations of
	 * this canvas with the same settings, so the settings stay visible. */
	const bool extraCanvas = !canvasCombo->currentData().toString().isEmpty();
	encoderMode->setItemText(0, extraCanvas ? T("Encoder.SharedCanvas") : T("Encoder.Shared"));
	canvasSharedNote->setVisible(extraCanvas && encoderMode->currentIndex() == 0);
	const bool own = UsesOwnSettings();
	customGroup->setVisible(own);
	/* Recordings always have their own audio encoders (one per track) */
	audioCustom->setVisible(own || config.IsRecord());
	audioSharedNote->setVisible(!own && !config.IsRecord());
}

bool TargetDialog::UsesOwnSettings() const
{
	return encoderMode->currentIndex() == 1 || !canvasCombo->currentData().toString().isEmpty();
}

void TargetDialog::showEvent(QShowEvent *event)
{
	QDialog::showEvent(event);
	ScheduleAdjustSize(true);
}

void TargetDialog::ScheduleAdjustSize(bool allowShrink)
{
	adjustShrink = adjustShrink || allowShrink;
	if (adjustPending)
		return;
	adjustPending = true;
	/* Wait until the layouts (and rebuilt encoder settings) are updated */
	QTimer::singleShot(0, this, [this]() {
		adjustPending = false;
		const bool shrink = adjustShrink;
		adjustShrink = false;
		AdjustSize(shrink);
	});
}

/* Resize the dialog so that the whole content fits, limited to the screen */
void TargetDialog::AdjustSize(bool allowShrink)
{
	/* Fixed size: as large as the biggest tab with an own encoder, so the
	 * window does not jump when switching tabs or encoder modes. */
	if (!isVisible() || sized)
		return;
	sized = true;
	allowShrink = true;

	customGroup->setVisible(true);
	audioCustom->setVisible(true);
	audioSharedNote->setVisible(false);

	QSize hint;
	for (QScrollArea *page : tabScrolls) {
		QWidget *content = page->widget();
		/* Pages that were never shown keep cached sizes: recompute every layout */
		for (QLayout *l : content->findChildren<QLayout *>())
			l->invalidate();
		for (QWidget *w : content->findChildren<QWidget *>())
			w->updateGeometry();
		content->layout()->invalidate();
		content->layout()->activate();
		hint = hint.expandedTo(content->sizeHint().expandedTo(content->minimumSizeHint()));
	}

	UpdateEncoderFields();

	const int frame = 2 * scroll->frameWidth();
	const int scrollBar = scroll->verticalScrollBar()->sizeHint().width();
	const int extraW = width() - scroll->width() + frame + scrollBar;
	const int extraH = height() - scroll->height() + frame;

	const QScreen *scr = screen();
	const QRect avail = scr ? scr->availableGeometry() : QRect(0, 0, 1920, 1080);

	int w = std::min(hint.width() + extraW, avail.width() * 9 / 10);
	int h = std::min(hint.height() + extraH, avail.height() * 9 / 10);
	w = std::max(w, minimumSizeHint().width());
	if (!allowShrink) {
		w = std::max(w, width());
		h = std::max(h, height());
	}
	resize(w, h);

	/* Always keep the dialog centered on its screen */
	QRect g = frameGeometry();
	g.moveCenter(avail.center());
	if (g.top() < avail.top())
		g.moveTop(avail.top());
	if (g.left() < avail.left())
		g.moveLeft(avail.left());
	move(g.topLeft());
}

bool TargetDialog::ParseResolution(int &w, int &h) const
{
	static const QRegularExpression re(QStringLiteral("^\\s*(\\d+)\\s*[xX\\x{00D7}]\\s*(\\d+)\\s*$"));
	const QRegularExpressionMatch m = re.match(resolution->currentText());
	if (!m.hasMatch())
		return false;
	w = m.captured(1).toInt();
	h = m.captured(2).toInt();
	return w >= 16 && h >= 16 && w <= 16384 && h <= 16384;
}

/* ------------------------------------------------------------------------- */

void TargetDialog::accept()
{
	if (nameEdit->text().trimmed().isEmpty()) {
		QMessageBox::warning(this, windowTitle(), T("Error.NameRequired"));
		nameEdit->setFocus();
		return;
	}

	if (config.IsRecord()) {
		const int tracks = CheckedTrackCount();
		if (tracks > MAX_OUTPUT_AUDIO_ENCODERS) {
			tabs->setCurrentIndex(2);
			QMessageBox::warning(this, windowTitle(), T("Error.TooManyTracks"));
			return;
		}
		if (tracks == 0) {
			tabs->setCurrentIndex(2);
			QMessageBox::warning(this, windowTitle(), T("Error.NoTracks"));
			return;
		}
		if (tracks > 1 && recordFormat->currentData().toString() == QStringLiteral("flv")) {
			QMessageBox::warning(this, windowTitle(), T("Error.FlvTracks"));
			return;
		}
		if (recordPath->text().trimmed().isEmpty()) {
			tabs->setCurrentIndex(0);
			QMessageBox::warning(this, windowTitle(), T("Error.RecordPath"));
			recordPath->setFocus();
			return;
		}
	} else if (IsCustomService()) {
		const QString url = serverEdit->text().trimmed();
		if (url.isEmpty()) {
			QMessageBox::warning(this, windowTitle(), T("Error.UrlRequired"));
			serverEdit->setFocus();
			return;
		}
		static const QStringList schemes = {QStringLiteral("rtmp://"), QStringLiteral("rtmps://"),
						    QStringLiteral("srt://"), QStringLiteral("rist://")};
		bool ok = false;
		for (const QString &s : schemes)
			ok = ok || url.startsWith(s, Qt::CaseInsensitive);
		if (!ok) {
			QMessageBox::warning(this, windowTitle(), T("Error.UrlScheme"));
			serverEdit->setFocus();
			return;
		}
	} else if (serverCombo->currentData().toString().isEmpty()) {
		QMessageBox::warning(this, windowTitle(), T("Error.UrlRequired"));
		return;
	}

	if (UsesOwnSettings()) {
		if (videoEncoder->count() == 0 || audioEncoder->count() == 0) {
			QMessageBox::warning(this, windowTitle(), T("Error.CreateEncoder"));
			return;
		}
		int w, h;
		if (rescale->isChecked() && !ParseResolution(w, h)) {
			QMessageBox::warning(this, windowTitle(), T("Error.Resolution"));
			resolution->setFocus();
			return;
		}
	}

	QDialog::accept();
}

TargetConfig TargetDialog::Result() const
{
	TargetConfig result = config;
	result.name = nameEdit->text().trimmed();
	result.autoStart = autoStart->isChecked();

	if (result.IsRecord()) {
		result.recordPath = recordPath->text().trimmed();
		result.recordFormat = recordFormat->currentData().toString();
		result.recordNoSpace = recordNoSpace->isChecked();
		result.recordFilenameFormat = recordFilename->text().trimmed();
		result.recordMuxerSettings = recordMuxer->text().trimmed();
	} else {
		obs_data_release(result.serviceSettings);
		result.serviceSettings = obs_data_create();
	}
	if (result.IsRecord()) {
		/* no platform */
	} else if (IsKickService()) {
		result.serviceType = QStringLiteral("rtmp_custom");
		obs_data_set_string(result.serviceSettings, "server", KickServer);
		obs_data_set_string(result.serviceSettings, "dragoncast_service", "kick");
	} else if (IsCustomService()) {
		result.serviceType = QStringLiteral("rtmp_custom");
		obs_data_set_string(result.serviceSettings, "server",
				    serverEdit->text().trimmed().toUtf8().constData());
		obs_data_set_bool(result.serviceSettings, "use_auth", useAuth->isChecked());
		obs_data_set_string(result.serviceSettings, "username", username->text().toUtf8().constData());
		obs_data_set_string(result.serviceSettings, "password", password->text().toUtf8().constData());
	} else {
		result.serviceType = QStringLiteral("rtmp_common");
		obs_data_apply(result.serviceSettings, commonSettings);
		obs_data_erase(result.serviceSettings, "show_all");
		obs_data_set_string(result.serviceSettings, "server",
				    serverCombo->currentData().toString().toUtf8().constData());
	}
	if (!result.IsRecord())
		obs_data_set_string(result.serviceSettings, "key", keyEdit->text().trimmed().toUtf8().constData());

	result.canvasUuid = canvasCombo->currentData().toString();
	result.customEncoder = encoderMode->currentIndex() == 1;
	if (audioTrack) {
		result.audioTrack = audioTrack->currentData().toInt();
	} else {
		result.audioSources.clear();
		for (QCheckBox *check : sourceChecks)
			if (check->isChecked())
				result.audioSources.append(check->property("uuid").toString());
		result.audioTracks = 0;
		for (int i = 0; i < trackChecks.size(); i++)
			if (trackChecks[i]->isChecked())
				result.audioTracks |= 1 << i;
		for (int i = 0; i < MAX_AUDIO_MIXES; i++)
			if (result.audioTracks & (1 << i)) {
				result.audioTrack = i + 1;
				break;
			}
	}

	result.videoEncoder = videoEncoder->currentData().toString();
	obs_data_release(result.videoSettings);
	result.videoSettings = obs_data_create();
	if (videoView)
		obs_data_apply(result.videoSettings, videoView->Settings());

	result.audioEncoder = audioEncoder->currentData().toString();
	obs_data_release(result.audioSettings);
	result.audioSettings = obs_data_create();
	if (audioView)
		obs_data_apply(result.audioSettings, audioView->Settings());

	result.rescale = rescale->isChecked();
	int w, h;
	if (ParseResolution(w, h)) {
		result.width = w;
		result.height = h;
	}
	return result;
}
