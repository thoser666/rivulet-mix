/*
 * Master Audio Mix plugin for OBS Studio
 *
 * Copyright (C) 2026 Steffen Brumm
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 2 of the License, or
 * (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License along
 * with this program. If not, see <https://www.gnu.org/licenses/>
 */

#include <obs-module.h>
#include <obs-frontend-api.h>
#include <util/bmem.h>
#include <util/config-file.h>
#include <util/platform.h>

#include <QAbstractItemView>
#include <QByteArray>
#include <QCheckBox>
#include <QComboBox>
#include <QFontMetrics>
#include <QHBoxLayout>
#include <QLabel>
#include <QPainter>
#include <QPushButton>
#include <QResizeEvent>
#include <QSignalBlocker>
#include <QSlider>
#include <QStringList>
#include <QTimer>
#include <QVBoxLayout>
#include <QWidget>

#include <algorithm>
#include <cmath>
#include <cstdio>

#include "master-mix-device.h"
#include "master-mix-dsp.h"
#include "master-mix-output.h"
#include "master-mix.h"

/* Meter widget */

namespace {

constexpr float kMinDb = -60.0f;
constexpr float kMaxDb = 10.0f;

float dbOf(float level)
{
	if (level <= 0.000001f)
		return kMinDb;
	return 20.0f * std::log10(level);
}

class MasterMeterWidget : public QWidget {
public:
	explicit MasterMeterWidget(QWidget *parent = nullptr)
		: QWidget(parent)
	{
		setMinimumSize(24, 120);
		setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Expanding);
	}

	void setPeak(float peak)
	{
		m_peak = peak;
		update();
	}

	void setPeakHold(float hold)
	{
		m_hold = hold;
		update();
	}

	void setClipping(bool clipping)
	{
		m_clipping = clipping;
		update();
	}

protected:
	void paintEvent(QPaintEvent *) override
	{
		QPainter p(this);
		const qreal w = width();
		const qreal h = height();

		p.fillRect(rect(), QColor(35, 35, 35));

		QLinearGradient grad(0.0, h, 0.0, 0.0);
		grad.setColorAt(0.00, QColor(70, 200, 80));
		grad.setColorAt(0.55, QColor(235, 200, 40));
		grad.setColorAt(0.85, QColor(235, 90, 60));
		grad.setColorAt(1.00, QColor(255, 40, 40));
		p.fillRect(rect(), grad);

		/* Darken everything above the current level. */
		const int yLevel = levelToY(m_peak);
		if (yLevel > 0) {
			p.fillRect(QRect(0, 0, (int)w, yLevel),
				   QColor(0, 0, 0, 170));
		}

		/* Peak hold line. */
		const int yHold = levelToY(m_hold);
		p.fillRect(QRect(0, yHold, (int)w, 2), QColor(235, 235, 235));

		/* Clipping indicator. */
		if (m_clipping) {
			p.setPen(QColor(255, 60, 60));
			QFont font = p.font();
			font.setBold(true);
			p.setFont(font);
			p.drawText(rect(), Qt::AlignCenter, "CLIP");
		}
	}

private:
	int levelToY(float level) const
	{
		const float db = std::clamp(dbOf(level), kMinDb, kMaxDb);
		return (int)(height() * (1.0f - (db - kMinDb) / (kMaxDb - kMinDb)));
	}

	float m_peak = 0.0f;
	float m_hold = 0.0f;
	bool m_clipping = false;
};

/* Track label that elides long names to the column width and keeps the
 * full text in its tooltip. OBS' track names can be arbitrarily long, but
 * the meter columns are narrow. */
class TrackLabel : public QLabel {
public:
	explicit TrackLabel(QWidget *parent = nullptr) : QLabel(parent)
	{
		setAlignment(Qt::AlignHCenter);
		setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
	}

	void setFullText(const QString &text)
	{
		m_fullText = text;
		applyElided();
	}

protected:
	void resizeEvent(QResizeEvent *event) override
	{
		QLabel::resizeEvent(event);
		applyElided();
	}

private:
	void applyElided()
	{
		const QString text = elidedText();
		if (text != QLabel::text())
			QLabel::setText(text);
	}

	QString elidedText() const
	{
		const int available = width() - 2;
		/* Before the first layout pass the width is unknown; show the
		 * full text and let resizeEvent elide it later. */
		if (available < 12)
			return m_fullText;
		return fontMetrics().elidedText(m_fullText, Qt::ElideRight,
						available);
	}

	QString m_fullText;
};

/* Dock widget */

class MasterMixDock : public QWidget {
public:
	explicit MasterMixDock(QWidget *parent = nullptr);

	/* Re-applies the core state to the controls (profile switch). */
	void refreshControls();

private:
	void refresh();
	void refreshDeviceList();
	void refreshTrackLabels();
	void refreshMonitorLoopWarning();
	void scheduleSave();

	MasterMeterWidget *m_masterMeter = nullptr;
	MasterMeterWidget *m_trackMeters[MASTER_MIX_MAX_TRACKS] = {};
	TrackLabel *m_trackLabels[MASTER_MIX_MAX_TRACKS] = {};
	QString m_trackNames[MASTER_MIX_MAX_TRACKS];
	QString m_trackTooltips[MASTER_MIX_MAX_TRACKS];

	QSlider *m_fader = nullptr;
	QLabel *m_valueLabel = nullptr;
	QSlider *m_monitorSlider = nullptr;
	QLabel *m_monitorValueLabel = nullptr;
	QPushButton *m_muteButton = nullptr;
	QPushButton *m_monitorButton = nullptr;
	QComboBox *m_deviceCombo = nullptr;
	QCheckBox *m_limiterCheck = nullptr;
	QLabel *m_limiterLabel = nullptr;
	QCheckBox *m_trimCheck = nullptr;
	QLabel *m_trimWarning = nullptr;
	QLabel *m_monitorLoopWarning = nullptr;
	QLabel *m_statusLabel = nullptr;
	QPushButton *m_statusClose = nullptr;
	QLabel *m_clipLabel = nullptr;
	QPushButton *m_resetButton = nullptr;
	QTimer *m_timer = nullptr;
	QTimer *m_saveTimer = nullptr;

	bool m_clipLatched = false;
	/* Text currently shown in the status line, so the 30 Hz poll only
	 * touches the widget when the core actually reported something new. */
	QString m_statusText;
	/* True while the Output Device list shows the "not connected" entry of
	 * a stored selection that is missing right now. */
	bool m_devicePendingShown = false;
	/* Throttles the 30 Hz refresh loop down to one track-name poll per
	 * second (names are edited in OBS' settings, not here). */
	int m_labelTick = 0;
	/* True while the loop warning is on screen, so the log line is
	 * written once per appearance and not once per poll. */
	bool m_monitorLoopLogged = false;
};

struct DeviceListEntry {
	QComboBox *combo;
};

static bool add_device_entry(void *data, const char *name, const char *id)
{
	auto *list = static_cast<DeviceListEntry *>(data);
	list->combo->addItem(QString::fromUtf8(name), QString::fromUtf8(id));
	return true;
}

/* The monitoring loop: the master bus is played on a device, and a Desktop
 * Audio source records that device and feeds it back into the tracks. OBS
 * keeps the selected monitoring device private, but writes it to the profile
 * config - "Audio"/"MonitoringDeviceId", the key Settings > Audio sets. An
 * empty monitor_id or output_id means that path is off. */
struct MonitorLoopCheck {
	QString monitor_id;
	QString output_id;
	QString loop_source;
	bool found = false;
};

static QString monitoringDeviceId()
{
	config_t *config = obs_frontend_get_profile_config();
	const char *id =
		config ? config_get_string(config, "Audio",
					   "MonitoringDeviceId")
		       : nullptr;
	/* A missing key means the default device, exactly as in OBS itself. */
	if (!id || !*id)
		return QStringLiteral("default");
	return QString::fromUtf8(id);
}

/* OBS records Desktop Audio with one source per device, and that source uses
 * the same device ids as the monitoring path. */
static bool isDesktopAudioSource(const char *id)
{
	if (!id)
		return false;
	const QString sourceId = QString::fromLatin1(id);
	return sourceId == QStringLiteral("wasapi_output_capture") ||
	       sourceId == QStringLiteral("pulse_output_capture") ||
	       sourceId == QStringLiteral("coreaudio_output_capture");
}

static bool isDefaultDeviceId(const QString &id)
{
	return id.compare(QStringLiteral("default"), Qt::CaseInsensitive) == 0;
}

/* "default" stands for the endpoint the system plays on right now. The backend
 * resolves it to an id (WASAPI's default render endpoint, PulseAudio's default
 * sink) without opening a device; the answer is kept for five seconds because
 * the dock asks once a second and the query is not free. */
static QString systemDefaultOutputId()
{
	static char *cached = nullptr;
	static uint64_t cachedNs = 0;
	const uint64_t now = os_gettime_ns();

	if (!cached || now < cachedNs || now - cachedNs > 5000000000ULL) {
		bfree(cached);
		cached = master_mix_default_output_device_id();
		cachedNs = now;
	}

	return cached ? QString::fromUtf8(cached) : QString();
}

/* Device ids are compared as the operating system writes them. "default" is
 * not a device but "whatever the system plays on": it matches itself, and it
 * matches a concrete id when that id is the current default endpoint - the
 * state a fresh profile is in, and the one where Desktop Audio follows the
 * system output while monitoring names the device it plays on. */
static bool sameDevice(const QString &a, const QString &b)
{
	if (a.isEmpty() || b.isEmpty())
		return false;

	const bool aDefault = isDefaultDeviceId(a);
	const bool bDefault = isDefaultDeviceId(b);
	/* Only needed when one side is the placeholder: resolving it asks the
	 * audio system and costs more than comparing two ids. */
	const QString resolved =
		aDefault != bDefault ? systemDefaultOutputId() : QString();

	const QByteArray aBytes = a.toUtf8();
	const QByteArray bBytes = b.toUtf8();
	const QByteArray defaultBytes = resolved.toUtf8();
	return master_mix_device_same(aBytes.constData(), bBytes.constData(),
				      defaultBytes.isEmpty()
					      ? nullptr
					      : defaultBytes.constData());
}

static bool findMonitorLoopSource(void *data, obs_source_t *source)
{
	auto *check = static_cast<MonitorLoopCheck *>(data);

	if (check->found)
		return false; /* one source is enough to name the loop */
	if (!isDesktopAudioSource(obs_source_get_id(source)))
		return true;
	if (!(obs_source_get_output_flags(source) & OBS_SOURCE_AUDIO))
		return true;
	/* An inactive source produces no audio, and a source that reaches no
	 * output track is not part of the sum the bus is made of. */
	if (!obs_source_active(source))
		return true;
	if (!(obs_source_get_audio_mixers(source) & 0x3Fu))
		return true;

	obs_data_t *settings = obs_source_get_settings(source);
	const QString device =
		QString::fromUtf8(obs_data_get_string(settings, "device_id"));
	obs_data_release(settings);

	if (sameDevice(device, check->monitor_id) ||
	    sameDevice(device, check->output_id)) {
		const char *name = obs_source_get_name(source);
		check->found = true;
		check->loop_source = name && *name
					     ? QString::fromUtf8(name)
					     : QStringLiteral("Desktop Audio");
		return false;
	}
	return true;
}

/* Rebuilds the Output Device combo from the current device list: Off, Default,
 * then every endpoint. A selection that is stored but not connected is
 * appended as its own entry, because the core keeps it and opens it as soon as
 * the device is back - the combo must show that instead of silently falling
 * back to "Off", which would claim the direct output is switched off. */
void MasterMixDock::refreshDeviceList()
{
	const QString selected =
		QString::fromUtf8(master_mix_get_output_device());
	const QSignalBlocker block(m_deviceCombo);

	m_deviceCombo->clear();
	m_deviceCombo->addItem(
		obs_module_text("MasterAudioMix.OutputDeviceOff"), QString());
	m_deviceCombo->addItem(
		obs_module_text("MasterAudioMix.OutputDeviceDefault"),
		QStringLiteral("default"));

	DeviceListEntry list = {m_deviceCombo};
	obs_enum_audio_monitoring_devices(add_device_entry, &list);

	int index = m_deviceCombo->findData(selected);
	m_devicePendingShown = false;
	if (index < 0 && !selected.isEmpty()) {
		m_deviceCombo->addItem(
			obs_module_text("MasterAudioMix.OutputDeviceMissing"),
			selected);
		index = m_deviceCombo->count() - 1;
		/* The name went with the device; the id is what is left. */
		m_deviceCombo->setItemData(index, selected, Qt::ToolTipRole);
		m_devicePendingShown = true;
	}

	m_deviceCombo->setCurrentIndex(index >= 0 ? index : 0);
}

/* Sets the monitor slider and its value label without running the handler.
 * Used for the initial state and after a profile switch, where the core
 * already holds the value and the handler would only queue a save. */
static void setMonitorVolumeValue(QSlider *slider, QLabel *label, int percent)
{
	const QSignalBlocker block(slider);
	slider->setValue(percent);
	label->setText(QStringLiteral("%1%").arg(percent));
}

MasterMixDock::MasterMixDock(QWidget *parent) : QWidget(parent)
{
	/* Master column: meter + fader + buttons. */
	auto *masterCol = new QVBoxLayout;
	masterCol->setSpacing(4);

	m_masterMeter = new MasterMeterWidget(this);
	masterCol->addWidget(m_masterMeter, 1);

	auto *masterLabel = new QLabel(
		obs_module_text("MasterAudioMix.Meter.Master"), this);
	masterLabel->setAlignment(Qt::AlignHCenter);
	masterCol->addWidget(masterLabel);

	auto *faderLabel = new QLabel(
		obs_module_text("MasterAudioMix.Fader.Label"), this);
	faderLabel->setAlignment(Qt::AlignHCenter);
	masterCol->addWidget(faderLabel);

	m_fader = new QSlider(Qt::Vertical, this);
	m_fader->setRange(0, 150);
	m_fader->setValue(100);
	m_fader->setTickPosition(QSlider::TicksRight);
	masterCol->addWidget(m_fader, 1);

	m_valueLabel = new QLabel("100%", this);
	m_valueLabel->setAlignment(Qt::AlignHCenter);
	masterCol->addWidget(m_valueLabel);

	m_muteButton = new QPushButton(
		obs_module_text("MasterAudioMix.Mute"), this);
	m_muteButton->setCheckable(true);
	masterCol->addWidget(m_muteButton);

	m_monitorButton = new QPushButton(
		obs_module_text("MasterAudioMix.Monitor"), this);
	m_monitorButton->setCheckable(true);
	masterCol->addWidget(m_monitorButton);

	/* Monitor volume: the level of the playback paths only (OBS monitoring
	 * and the output device). The master meter, the clipping indicator and
	 * the stream mix stay untouched, so it is the headphone level while the
	 * master fader keeps its meaning - and, with Trim All Sources, the only
	 * volume that does not change the stream. */
	auto *monitorVolumeRow = new QHBoxLayout;
	monitorVolumeRow->setSpacing(4);
	auto *monitorVolumeLabel = new QLabel(
		obs_module_text("MasterAudioMix.MonitorVolume"), this);
	monitorVolumeRow->addWidget(monitorVolumeLabel);
	m_monitorSlider = new QSlider(Qt::Horizontal, this);
	m_monitorSlider->setRange(0, 100);
	m_monitorSlider->setToolTip(
		obs_module_text("MasterAudioMix.MonitorVolumeTip"));
	monitorVolumeRow->addWidget(m_monitorSlider, 1);
	m_monitorValueLabel = new QLabel(this);
	monitorVolumeRow->addWidget(m_monitorValueLabel);
	masterCol->addLayout(monitorVolumeRow);

	/* Output device (direct playback of the master bus). */
	auto *deviceRow = new QHBoxLayout;
	auto *deviceLabel = new QLabel(
		obs_module_text("MasterAudioMix.OutputDevice"), this);
	deviceRow->addWidget(deviceLabel);
	m_deviceCombo = new QComboBox(this);
	refreshDeviceList();
	deviceRow->addWidget(m_deviceCombo, 1);

	/* Master limiter: keeps the monitored/direct bus at -1 dBFS instead of
	 * letting a hot mix hard-clip. Off by default. */
	m_limiterCheck = new QCheckBox(
		obs_module_text("MasterAudioMix.Limiter"), this);
	m_limiterCheck->setToolTip(
		obs_module_text("MasterAudioMix.LimiterTip"));

	/* Trim All Sources mode with an explicit warning. */
	m_trimCheck = new QCheckBox(
		obs_module_text("MasterAudioMix.TrimMode"), this);
	m_trimWarning = new QLabel(
		obs_module_text("MasterAudioMix.TrimWarning"), this);
	m_trimWarning->setWordWrap(true);
	m_trimWarning->setStyleSheet(
		"color: #f0a020; font-weight: bold; font-size: 10px;");
	m_trimWarning->setVisible(false);

	/* The loop the plugin cannot close, only name: the bus is played on a
	 * device, and a Desktop Audio source records that same device. Shown
	 * while both are true, so the reverb is explained where it is heard. */
	m_monitorLoopWarning = new QLabel(
		obs_module_text("MasterAudioMix.MonitorLoopWarning"), this);
	m_monitorLoopWarning->setWordWrap(true);
	m_monitorLoopWarning->setStyleSheet(
		"color: #ff5c5c; font-weight: bold; font-size: 10px;");
	m_monitorLoopWarning->setVisible(false);

	/* One-line status for failures that used to end up in the OBS log only
	 * (device could not be opened, settings could not be saved, trim
	 * journal could not be applied completely). Dismissible, because a
	 * stale message is worse than none. */
	auto *statusRow = new QHBoxLayout;
	statusRow->setSpacing(4);
	m_statusLabel = new QLabel(this);
	m_statusLabel->setWordWrap(true);
	m_statusLabel->setTextInteractionFlags(Qt::TextSelectableByMouse);
	m_statusLabel->setVisible(false);
	statusRow->addWidget(m_statusLabel, 1);
	m_statusClose = new QPushButton(QStringLiteral("X"), this);
	m_statusClose->setFixedWidth(22);
	m_statusClose->setToolTip(
		obs_module_text("MasterAudioMix.StatusDismiss"));
	m_statusClose->setVisible(false);
	statusRow->addWidget(m_statusClose, 0, Qt::AlignTop);

	/* Clip + reset row. */
	auto *clipRow = new QHBoxLayout;
	m_clipLabel = new QLabel(
		obs_module_text("MasterAudioMix.Clip"), this);
	m_clipLabel->setStyleSheet("color: #ff3c3c; font-weight: bold;");
	m_clipLabel->setVisible(false);
	clipRow->addWidget(m_clipLabel, 1);

	/* Gain reduction the limiter is applying right now ("Limiter -3.2 dB").
	 * Hidden while it is not acting, so the row stays quiet. */
	m_limiterLabel = new QLabel(this);
	m_limiterLabel->setStyleSheet("color: #8ab4f8; font-weight: bold;");
	m_limiterLabel->setVisible(false);
	clipRow->addWidget(m_limiterLabel, 1);

	m_resetButton = new QPushButton(
		obs_module_text("MasterAudioMix.ResetPeak"), this);
	clipRow->addWidget(m_resetButton);

	/* Track meters. */
	auto *tracksRow = new QHBoxLayout;
	tracksRow->setSpacing(4);
	const char *feedbackTip =
		obs_module_text("MasterAudioMix.FeedbackWarning");
	for (int i = 0; i < MASTER_MIX_MAX_TRACKS; i++) {
		auto *col = new QVBoxLayout;
		col->setSpacing(2);
		m_trackMeters[i] = new MasterMeterWidget(this);
		m_trackMeters[i]->setToolTip(feedbackTip);
		col->addWidget(m_trackMeters[i], 1);
		m_trackLabels[i] = new TrackLabel(this);
		m_trackLabels[i]->setStyleSheet("font-size: 9px;");
		col->addWidget(m_trackLabels[i]);
		tracksRow->addLayout(col, 1);
	}

	/* Assemble. */
	auto *root = new QVBoxLayout(this);
	root->setSpacing(6);
	auto *topRow = new QHBoxLayout;
	topRow->setSpacing(8);
	topRow->addLayout(masterCol);
	topRow->addLayout(tracksRow, 1);
	root->addLayout(topRow, 1);
	root->addLayout(deviceRow);
	root->addWidget(m_limiterCheck);
	root->addWidget(m_trimCheck);
	root->addWidget(m_trimWarning);
	root->addWidget(m_monitorLoopWarning);
	root->addLayout(statusRow);
	root->addLayout(clipRow);
	root->addStretch(0);

	/* Signals. */
	connect(m_fader, &QSlider::valueChanged, this, [this](int value) {
		master_mix_set_gain(value / 100.0f);
		m_valueLabel->setText(QString("%1%").arg(value));
		scheduleSave();
	});
	connect(m_muteButton, &QPushButton::toggled, this,
		[this](bool checked) {
			master_mix_set_muted(checked);
			scheduleSave();
		});
	connect(m_monitorButton, &QPushButton::toggled, this,
		[this](bool checked) {
			master_mix_set_monitoring(checked);
			refreshMonitorLoopWarning();
			scheduleSave();
		});
	connect(m_monitorSlider, &QSlider::valueChanged, this,
		[this](int value) {
			master_mix_set_monitor_gain(
				master_mix_dsp_monitor_gain_from_percent(value));
			m_monitorValueLabel->setText(
				QStringLiteral("%1%").arg(value));
			scheduleSave();
		});
	connect(m_deviceCombo,
		QOverload<int>::of(&QComboBox::currentIndexChanged), this,
		[this](int index) {
			const QString id =
				m_deviceCombo->itemData(index).toString();
			master_mix_set_output_device(id.toUtf8().constData());
			refreshMonitorLoopWarning();
			scheduleSave();
		});
	connect(m_limiterCheck, &QCheckBox::toggled, this,
		[this](bool checked) {
			master_mix_set_limiter(checked);
			scheduleSave();
		});
	connect(m_trimCheck, &QCheckBox::toggled, this,
		[this](bool checked) {
			master_mix_set_trim_mode(checked);
			m_trimWarning->setVisible(checked);
		});
	connect(m_resetButton, &QPushButton::clicked, this, [this]() {
		m_clipLatched = false;
		m_clipLabel->setVisible(false);
		master_mix_reset_peak_hold();
	});
	connect(m_statusClose, &QPushButton::clicked, this,
		[]() { master_mix_clear_status(); });

	/* Initial state from the core.
	 *
	 * The handlers above must not run here: they call scheduleSave(),
	 * and this block executes before m_saveTimer exists. Blocked, so no
	 * handler can observe a half-constructed dock. */
	{
		const QSignalBlocker blockFader(m_fader);
		const QSignalBlocker blockMute(m_muteButton);
		const QSignalBlocker blockMonitor(m_monitorButton);
		const QSignalBlocker blockTrim(m_trimCheck);
		const QSignalBlocker blockLimiter(m_limiterCheck);

		m_fader->setValue(
			(int)std::lround(master_mix_get_gain() * 100.0f));
		setMonitorVolumeValue(
			m_monitorSlider, m_monitorValueLabel,
			(int)std::lround(master_mix_get_monitor_gain() * 100.0f));
		m_muteButton->setChecked(master_mix_get_muted());
		m_monitorButton->setChecked(master_mix_get_monitoring());
		m_limiterCheck->setChecked(master_mix_get_limiter());
		m_trimCheck->setChecked(master_mix_get_trim_mode());
		m_trimWarning->setVisible(master_mix_get_trim_mode());
	}

	/* Initial track names from OBS' profile (falls back to "Track N"). */
	refreshTrackLabels();

	/* Meter refresh loop (~30 Hz). */
	m_timer = new QTimer(this);
	m_timer->setInterval(33);
	connect(m_timer, &QTimer::timeout, this, [this]() { refresh(); });
	m_timer->start();

	/* Debounced settings save: restart the timer on every change and
	 * write once ~400 ms after the last one, so a fader drag does not
	 * hit the disk on every tick. */
	m_saveTimer = new QTimer(this);
	m_saveTimer->setSingleShot(true);
	m_saveTimer->setInterval(400);
	connect(m_saveTimer, &QTimer::timeout, this,
		[]() { master_mix_save_settings(); });
}

/* Text for the core's status message.
 *
 * The core reports which message happened plus its arguments - never a
 * sentence, because the wording is part of the UI language and only this side
 * knows it. Every case maps to a key in data/locale (en-US.ini, de-DE.ini); a
 * new message in master-mix.h therefore needs one entry per locale file and
 * one case here.
 *
 * Arguments per message (see enum master_mix_status_message):
 *   TRIM_JOURNAL_PARTIAL   values[0..3] = restored, total, kept, dropped
 *   TRIM_JOURNAL_RESTORED  values[0]    = restored
 *   TRIM_NO_SOURCES        none
 *   DEVICE_FAILED          detail      = device id
 *   DEVICE_MISSING         detail      = device id
 *   DEVICE_LOST            detail      = device id
 *   SAVE_FAILED            detail      = settings file path */
static QString statusMessageText(const struct master_mix_status &status)
{
	auto text = [](const char *key) {
		return QString::fromUtf8(obs_module_text(key));
	};

	switch (status.message) {
	case MASTER_MIX_STATUS_MESSAGE_TRIM_JOURNAL_PARTIAL:
		return text("MasterAudioMix.StatusTrimPartial")
			.arg(status.values[0])
			.arg(status.values[1])
			.arg(status.values[2])
			.arg(status.values[3]);
	case MASTER_MIX_STATUS_MESSAGE_TRIM_JOURNAL_RESTORED:
		return text("MasterAudioMix.StatusTrimRestored")
			.arg(status.values[0]);
	case MASTER_MIX_STATUS_MESSAGE_TRIM_NO_SOURCES:
		return text("MasterAudioMix.StatusTrimNoSources");
	case MASTER_MIX_STATUS_MESSAGE_DEVICE_FAILED:
		return text("MasterAudioMix.StatusDeviceFailed")
			.arg(QString::fromUtf8(status.detail));
	case MASTER_MIX_STATUS_MESSAGE_DEVICE_MISSING:
		return text("MasterAudioMix.StatusDeviceGone")
			.arg(QString::fromUtf8(status.detail));
	case MASTER_MIX_STATUS_MESSAGE_DEVICE_LOST:
		return text("MasterAudioMix.StatusDeviceLost")
			.arg(QString::fromUtf8(status.detail));
	case MASTER_MIX_STATUS_MESSAGE_SAVE_FAILED:
		return text("MasterAudioMix.StatusSaveFailed")
			.arg(QString::fromUtf8(status.detail));
	case MASTER_MIX_STATUS_MESSAGE_NONE:
		break;
	}

	return QString();
}

void MasterMixDock::refresh()
{
	struct master_mix_levels levels;
	master_mix_get_levels(&levels);

	m_masterMeter->setPeak(levels.peak);
	m_masterMeter->setPeakHold(levels.peak_hold);
	m_masterMeter->setClipping(levels.clipping);

	if (levels.clipping)
		m_clipLatched = true;
	m_clipLabel->setVisible(m_clipLatched);

	/* Show the limiter's current gain reduction, but only while it is
	 * actually working (> 0.1 dB); an idle limiter should stay quiet. */
	if (levels.limiter_reduction >= 0.1f) {
		m_limiterLabel->setText(
			QString::fromUtf8(
				obs_module_text("MasterAudioMix.LimiterActive"))
				.arg(levels.limiter_reduction, 0, 'f', 1));
		m_limiterLabel->setVisible(true);
	} else {
		m_limiterLabel->setVisible(false);
	}

	for (int i = 0; i < MASTER_MIX_MAX_TRACKS; i++)
		m_trackMeters[i]->setPeak(levels.track_peaks[i]);

	if (++m_labelTick >= 30) {
		m_labelTick = 0;
		refreshTrackLabels();
		refreshMonitorLoopWarning();
		/* A stored device that is missing is listed as "not connected"
		 * while the core waits for it (at startup, and when a device is
		 * unplugged while it is playing). The entry has to appear and
		 * disappear with that state, so the list is rebuilt whenever it
		 * changes - but not while the popup is open, where a rebuild would
		 * close it. */
		const bool devicePending =
			master_mix_output_device_pending();
		if (m_devicePendingShown != devicePending &&
		    !m_deviceCombo->view()->isVisible())
			refreshDeviceList();
	}

	/* Status line. Polled with the meters (instead of only on a signal), so
	 * a message reported before the dock existed - during settings load or
	 * the first device open - is shown as well. The text is built here and
	 * not in the core, so it follows the UI language. */
	struct master_mix_status status;
	if (master_mix_get_status(&status)) {
		const QString text = statusMessageText(status);
		if (text != m_statusText) {
			m_statusText = text;
			m_statusLabel->setText(text);
			/* A headless run (CI, docker/run.sh) has no way to look
			 * at the dock; logging the line it shows is what makes
			 * the status observable in obs.log. The QByteArray is
			 * kept in a variable: logging constData() of a
			 * temporary printed only its first word. */
			const QByteArray utf8 = text.toUtf8();
			blog(LOG_INFO, "[Master Audio Mix] status: %s",
			     utf8.constData());
			const char *colour =
				status.kind == MASTER_MIX_STATUS_ERROR
					? "#ff5c5c"
					: status.kind == MASTER_MIX_STATUS_WARNING
						  ? "#f0a020"
						  : "#8ab4f8";
			m_statusLabel->setStyleSheet(
				QString("color: %1; font-weight: bold;")
					.arg(colour));
		}
		m_statusLabel->setVisible(true);
		m_statusClose->setVisible(true);
	} else if (!m_statusText.isEmpty()) {
		/* Dismissed or cleared by the core. */
		m_statusText.clear();
		m_statusLabel->clear();
		m_statusLabel->setVisible(false);
		m_statusClose->setVisible(false);
	}
}

/* OBS stores the per-track names in the profile config
 * (Settings > Output > Advanced > Audio). Missing names yield an empty
 * string so the caller can fall back to a source name or "Track N". */
static QString obsTrackName(int index)
{
	config_t *config = obs_frontend_get_profile_config();
	if (!config)
		return QString();

	/* OBS spells the keys "Track1Name" .. "Track6Name". The array is
	 * sized for anything an int can produce ("Track" + 11 digits +
	 * "Name" + NUL = 21), so the snprintf cannot be truncated and the
	 * file stays clean under -Wformat-truncation / -Werror. */
	char key[24];
	snprintf(key, sizeof(key), "Track%dName", index + 1);

	const char *name = config_get_string(config, "AdvOut", key);
	return name ? QString::fromUtf8(name).trimmed() : QString();
}

/* Sources routed to each output track. OBS' audio mixer renames sources,
 * not tracks, so the dock uses a source as the label for a track when it is
 * the only source routed to that track (e.g. "Mic", "Game"). Sources that
 * feed several tracks, or several sources on one track, stay unlabelled so
 * the meter keeps its neutral "Track N" name. The tooltip lists them all. */
struct TrackSources {
	QStringList exclusive;
	QStringList all;
};

static bool collectTrackSource(void *data, obs_source_t *source)
{
	auto *tracks = static_cast<TrackSources *>(data);

	if (!(obs_source_get_output_flags(source) & OBS_SOURCE_AUDIO))
		return true;

	/* Ignore the high bits some plugins use; only six mixes exist. */
	const uint32_t mixers = obs_source_get_audio_mixers(source) & 0x3Fu;
	if (!mixers)
		return true;

	const char *name = obs_source_get_name(source);
	if (!name || !*name)
		return true;

	const QString sourceName = QString::fromUtf8(name).trimmed();
	if (sourceName.isEmpty())
		return true;

	int trackCount = 0;
	for (int i = 0; i < MASTER_MIX_MAX_TRACKS; i++) {
		if (mixers & (1u << i))
			trackCount++;
	}

	for (int i = 0; i < MASTER_MIX_MAX_TRACKS; i++) {
		if (!(mixers & (1u << i)))
			continue;
		tracks[i].all.append(sourceName);
		if (trackCount == 1)
			tracks[i].exclusive.append(sourceName);
	}

	return true;
}

void MasterMixDock::refreshTrackLabels()
{
	const QString fallback =
		QString::fromUtf8(obs_module_text("MasterAudioMix.TrackLabel"));
	const QString sourcesLabel =
		QString::fromUtf8(obs_module_text("MasterAudioMix.Sources"));
	const QString warning = QString::fromUtf8(
		obs_module_text("MasterAudioMix.FeedbackWarning"));

	TrackSources sources[MASTER_MIX_MAX_TRACKS];
	obs_enum_sources(collectTrackSource, sources);

	for (int i = 0; i < MASTER_MIX_MAX_TRACKS; i++) {
		const QString full =
			QString("%1 %2").arg(fallback).arg(i + 1);
		const QString custom = obsTrackName(i);
		QString display;
		if (!custom.isEmpty())
			display = custom;
		else if (sources[i].exclusive.size() == 1)
			display = sources[i].exclusive.first();
		else
			display = full;

		if (display != m_trackNames[i]) {
			m_trackNames[i] = display;
			m_trackLabels[i]->setFullText(display);
			blog(LOG_DEBUG,
			     "[Master Audio Mix] track %d label: '%s'", i + 1,
			     display.toUtf8().constData());
		}

		QString tip;
		if (display == full)
			tip = warning;
		else
			tip = QString("%1 (%2)").arg(display, full);
		if (!sources[i].all.isEmpty()) {
			tip += QString("\n%1: %2")
				       .arg(sourcesLabel,
					    sources[i].all.join(", "));
		}
		tip += QString("\n%1").arg(warning);

		if (tip != m_trackTooltips[i]) {
			m_trackTooltips[i] = tip;
			m_trackMeters[i]->setToolTip(tip);
		}
	}
}

/* Shows the loop warning while a device the bus plays on is the device a
 * Desktop Audio source records. Both paths are checked: OBS monitoring (the
 * profile's Monitoring Device) and the direct output device. The source has to
 * be active and routed to an output track, otherwise nothing comes back into
 * the sum. */
void MasterMixDock::refreshMonitorLoopWarning()
{
	MonitorLoopCheck check;
	if (master_mix_get_monitoring())
		check.monitor_id = monitoringDeviceId();
	const char *output = master_mix_get_output_device();
	if (output && *output)
		check.output_id = QString::fromUtf8(output);

	if (!check.monitor_id.isEmpty() || !check.output_id.isEmpty())
		obs_enum_sources(findMonitorLoopSource, &check);

	const bool loop = check.found;
	if (loop) {
		m_monitorLoopWarning->setText(
			QString::fromUtf8(obs_module_text(
				"MasterAudioMix.MonitorLoopWarning"))
				.arg(check.loop_source));
	}
	if (loop != m_monitorLoopWarning->isVisible())
		m_monitorLoopWarning->setVisible(loop);

	if (!loop) {
		m_monitorLoopLogged = false;
	} else if (!m_monitorLoopLogged) {
		/* Written once per appearance, so obs.log explains a headless or
		 * dock-less run too. */
		m_monitorLoopLogged = true;
		blog(LOG_WARNING,
		     "[Master Audio Mix] Desktop Audio source '%s' records the "
		     "device the master bus plays on: the bus is summed into "
		     "itself (monitoring loop)",
		     check.loop_source.toUtf8().constData());
	}
}

/* Re-reads the controls from the core after a profile switch. The core
 * already holds the new values, so the widgets only have to catch up.
 * Signals stay blocked: the handlers would call the same setters with the
 * same values and then queue a save of a profile that is already
 * correct. */
void MasterMixDock::refreshControls()
{
	const QSignalBlocker blockFader(m_fader);
	const QSignalBlocker blockMute(m_muteButton);
	const QSignalBlocker blockTrim(m_trimCheck);
	const QSignalBlocker blockLimiter(m_limiterCheck);

	m_fader->setValue((int)std::lround(master_mix_get_gain() * 100.0f));
	setMonitorVolumeValue(m_monitorSlider, m_monitorValueLabel,
			      (int)std::lround(master_mix_get_monitor_gain() *
					       100.0f));
	m_muteButton->setChecked(master_mix_get_muted());
	m_monitorButton->setChecked(master_mix_get_monitoring());
	m_limiterCheck->setChecked(master_mix_get_limiter());

	/* A profile switch and a scene-collection switch both end the trim
	 * mode in the core (its sources are gone), so the controls have to
	 * follow instead of showing a checked box for an inactive mode. */
	const bool trimming = master_mix_get_trim_mode();
	m_trimCheck->setChecked(trimming);
	m_trimWarning->setVisible(trimming);

	/* Rebuilding the list also picks the stored device up again: after a
	 * profile switch it may be one that is not connected, and the entry for
	 * it has to appear here too. */
	refreshDeviceList();

	/* Track names are stored per profile. */
	refreshTrackLabels();
}

void MasterMixDock::scheduleSave()
{
	/* Defensive only: the constructor blocks signals, so no handler runs
	 * before m_saveTimer exists. Kept so that a future early call cannot
	 * reach a null timer. */
	if (m_saveTimer)
		m_saveTimer->start();
}

} // namespace

/* Dock lifecycle (extern "C", called from plugin-main.c) */

static MasterMixDock *s_dock = nullptr;

extern "C" void master_mix_create_dock(void)
{
	if (s_dock)
		return;

	auto *dock = new MasterMixDock();
	dock->setObjectName("masterAudioMixDock");

	if (obs_frontend_add_dock_by_id(
		    "master_audio_mix_dock",
		    obs_module_text("MasterAudioMix.Dock.Title"), dock)) {
		s_dock = dock;
		blog(LOG_INFO, "[Master Audio Mix] dock created");
	} else {
		/* The frontend rejected the dock; it never took ownership. */
		delete dock;
	}
}

extern "C" void master_mix_destroy_dock(void)
{
	if (!s_dock)
		return;

	/* obs_frontend_remove_dock deletes the dock wrapper (and with it our
	 * widget, which is a child of the wrapper). */
	obs_frontend_remove_dock("master_audio_mix_dock");
	s_dock = nullptr;
}

extern "C" void master_mix_dock_refresh(void)
{
	if (s_dock)
		s_dock->refreshControls();
}
