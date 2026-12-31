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

#include <QAbstractItemView>
#include <QAction>
#include <QApplication>
#include <QByteArray>
#include <QCheckBox>
#include <QComboBox>
#include <QDoubleSpinBox>
#include <QFileDialog>
#include <QHideEvent>
#include <QFontMetrics>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QInputDialog>
#include <QLabel>
#include <QLineEdit>
#include <QMainWindow>
#include <QMessageBox>
#include <QPainter>
#include <QPushButton>
#include <QResizeEvent>
#include <QSignalBlocker>
#include <QSlider>
#include <QSpinBox>
#include <QStandardPaths>
#include <QStringList>
#include <QTimer>
#include <QVBoxLayout>
#include <QWidget>
#include <QWindow>

#include <algorithm>
#include <cmath>
#include <cstdio>

#include "master-mix-device.h"
#include "master-mix-dip.h"
#include "master-mix-dsp.h"
#include "master-mix-loudness.h"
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
	/* Syncs only the cough/privacy buttons and active-dip label. */
	void refreshDipControls();

protected:
	void hideEvent(QHideEvent *event) override;

private:
	void refresh();
	void refreshDeviceList();
	void refreshTrackLabels();
	void refreshMonitorLoopWarning();
	void releaseCough();
	void updateRecorderControls();
	void scheduleSave();
	void rebuildPresetCombo();
	void rebuildSendRows();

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
	QPushButton *m_coughButton = nullptr;
	QPushButton *m_privacyButton = nullptr;
	QLabel *m_dipLabel = nullptr;
	QDoubleSpinBox *m_dipLevelSpin = nullptr;
	QCheckBox *m_dipFullMuteCheck = nullptr;
	QSpinBox *m_dipFadeSpin = nullptr;
	bool m_dipShownDown = false;
	QComboBox *m_deviceCombo = nullptr;
	QSlider *m_trackFaders[MASTER_MIX_MAX_TRACKS] = {};
	QPushButton *m_trackMuteButtons[MASTER_MIX_MAX_TRACKS] = {};
	QCheckBox *m_limiterCheck = nullptr;
	QDoubleSpinBox *m_limiterThreshold = nullptr;
	QSpinBox *m_limiterRelease = nullptr;
	QLabel *m_limiterLabel = nullptr;
	QCheckBox *m_compressorCheck = nullptr;
	QDoubleSpinBox *m_compressorThreshold = nullptr;
	QDoubleSpinBox *m_compressorRatio = nullptr;
	QSpinBox *m_compressorAttack = nullptr;
	QSpinBox *m_compressorRelease = nullptr;
	QLabel *m_compressorLabel = nullptr;
	QCheckBox *m_duckCheck = nullptr;
	QComboBox *m_duckTriggerCombo = nullptr;
	QComboBox *m_duckTargetCombo = nullptr;
	QSpinBox *m_duckAmount = nullptr;
	QCheckBox *m_eqCheck = nullptr;
	QCheckBox *m_eqBandEnabled[MASTER_MIX_EQ_BANDS] = {};
	QDoubleSpinBox *m_eqBandFreq[MASTER_MIX_EQ_BANDS] = {};
	QDoubleSpinBox *m_eqBandGain[MASTER_MIX_EQ_BANDS] = {};
	QDoubleSpinBox *m_eqBandQ[MASTER_MIX_EQ_BANDS] = {};
	QComboBox *m_meterModeCombo = nullptr;
	QLabel *m_meterValueLabel = nullptr;
	QLabel *m_loudnessWarning = nullptr;
	QComboBox *m_presetCombo = nullptr;
	QPushButton *m_presetSaveButton = nullptr;
	QPushButton *m_presetDeleteButton = nullptr;
	QWidget *m_sendRowsWidget = nullptr;
	QVBoxLayout *m_sendRowsLayout = nullptr;
	QPushButton *m_sendAddButton = nullptr;
	struct SendRow {
		QWidget *widget = nullptr;
		QComboBox *device = nullptr;
		QComboBox *track = nullptr;
		QSpinBox *gain = nullptr;
		QPushButton *remove = nullptr;
	};
	SendRow m_sendRows[MASTER_MIX_MAX_MONITOR_OUTPUTS];
	int m_sendRowCount = 0;
	unsigned m_revision = 0;
	QCheckBox *m_trimCheck = nullptr;
	QLabel *m_trimWarning = nullptr;
	QLabel *m_monitorLoopWarning = nullptr;
	QWidget *m_monitorLoopActions = nullptr;
	QPushButton *m_loopDisableMonitorButton = nullptr;
	QPushButton *m_loopChangeDeviceButton = nullptr;
	QLineEdit *m_recordDirEdit = nullptr;
	QPushButton *m_recordBrowseButton = nullptr;
	QComboBox *m_recordFormatCombo = nullptr;
	QPushButton *m_recordButton = nullptr;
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
	/* True while the recorder button and the disabled folder/format fields
	 * show a running recording (updated from the core poll). */
	bool m_recorderActiveShown = false;
	/* Throttles the 30 Hz refresh loop down to one track-name poll per
	 * second (names are edited in OBS' settings, not here). */
	int m_labelTick = 0;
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

/* OBS has no frontend API call that opens Settings. Triggering the main
 * window's own Settings action is the same path as File -> Settings; if a
 * future OBS UI drops that action, say so in the log instead of crashing. */
static void openOBSSettings()
{
	auto *mainWindow = static_cast<QMainWindow *>(
		obs_frontend_get_main_window());
	QAction *action = mainWindow
				  ? mainWindow->findChild<QAction *>(
					    QStringLiteral("action_Settings"))
				  : nullptr;
	if (action) {
		action->trigger();
		return;
	}
	blog(LOG_WARNING,
	     "[Master Audio Mix] could not open OBS Settings; open Settings -> "
	     "Audio manually");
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

/* Sets the master fader and its value label without running the handler.
 * Used for the initial state, after a preset recall and after a profile
 * switch, where the core already holds the value and the handler would only
 * queue a save. */
static void setMasterGainValue(QSlider *slider, QLabel *label, int percent)
{
	const QSignalBlocker block(slider);
	slider->setValue(percent);
	label->setText(QStringLiteral("%1%").arg(percent));
}

/* Fills a send row's device combo: Off, Default, every endpoint, plus a
 * stored selection that is not connected right now. */
static void fillSendDeviceCombo(QComboBox *combo, const QString &selected)
{
	combo->clear();
	combo->addItem(obs_module_text("MasterAudioMix.OutputDeviceOff"),
		       QString());
	combo->addItem(obs_module_text("MasterAudioMix.OutputDeviceDefault"),
		       QStringLiteral("default"));
	DeviceListEntry list = {combo};
	obs_enum_audio_monitoring_devices(add_device_entry, &list);

	int index = combo->findData(selected);
	if (index < 0 && !selected.isEmpty()) {
		combo->addItem(
			obs_module_text("MasterAudioMix.OutputDeviceMissing"),
			selected);
		index = combo->count() - 1;
	}
	combo->setCurrentIndex(index >= 0 ? index : 0);
}

void MasterMixDock::rebuildPresetCombo()
{
	const QSignalBlocker block(m_presetCombo);
	m_presetCombo->clear();
	const size_t count = master_mix_get_preset_count();
	for (size_t i = 0; i < count; i++)
		m_presetCombo->addItem(
			QString::fromUtf8(master_mix_get_preset_name(i)));
	if (count == 0) {
		m_presetCombo->addItem(QString::fromUtf8(
			obs_module_text("MasterAudioMix.PresetNone")));
		m_presetCombo->setEnabled(false);
		m_presetDeleteButton->setEnabled(false);
	} else {
		m_presetCombo->setEnabled(true);
		m_presetDeleteButton->setEnabled(true);
		int current = master_mix_get_preset_index();
		if (current < 0)
			current = 0;
		if (current >= (int)count)
			current = (int)count - 1;
		m_presetCombo->setCurrentIndex(current);
	}
}

void MasterMixDock::rebuildSendRows()
{
	for (int i = 0; i < m_sendRowCount; i++) {
		if (m_sendRows[i].widget) {
			/* The rebuild can run from a button of one of these rows
			 * (the remove button), so the widget must not be deleted
			 * while it is still emitting its signal. */
			QWidget *old = m_sendRows[i].widget;
			m_sendRowsLayout->removeWidget(old);
			old->hide();
			old->deleteLater();
			m_sendRows[i] = SendRow();
		}
	}
	m_sendRowCount = 0;

	struct master_mix_monitor_output configs[MASTER_MIX_MAX_MONITOR_OUTPUTS];
	const size_t count = master_mix_get_monitor_outputs(
		configs, MASTER_MIX_MAX_MONITOR_OUTPUTS);
	const QString trackWord =
		QString::fromUtf8(obs_module_text("MasterAudioMix.TrackLabel"));

	for (size_t i = 0; i < count && i < MASTER_MIX_MAX_MONITOR_OUTPUTS;
	     i++) {
		auto *row = new QWidget(m_sendRowsWidget);
		auto *rowLayout = new QHBoxLayout(row);
		rowLayout->setContentsMargins(0, 0, 0, 0);
		rowLayout->setSpacing(4);

		auto *device = new QComboBox(row);
		fillSendDeviceCombo(device,
				    QString::fromUtf8(configs[i].device));
		auto *track = new QComboBox(row);
		for (int t = 0; t < MASTER_MIX_MAX_TRACKS; t++)
			track->addItem(QString("%1 %2").arg(trackWord).arg(t + 1),
				       t);
		track->setCurrentIndex(track->findData(configs[i].track));
		auto *gain = new QSpinBox(row);
		gain->setRange(0, 150);
		gain->setSuffix(QStringLiteral(" %"));
		gain->setValue((int)std::lround(configs[i].gain * 100.0f));
		auto *remove = new QPushButton(QStringLiteral("X"), row);
		remove->setFixedWidth(22);
		remove->setToolTip(obs_module_text(
			"MasterAudioMix.MonitorOutputRemove"));

		rowLayout->addWidget(device, 1);
		rowLayout->addWidget(track);
		rowLayout->addWidget(gain);
		rowLayout->addWidget(remove);
		m_sendRowsLayout->addWidget(row);

		m_sendRows[m_sendRowCount].widget = row;
		m_sendRows[m_sendRowCount].device = device;
		m_sendRows[m_sendRowCount].track = track;
		m_sendRows[m_sendRowCount].gain = gain;
		m_sendRows[m_sendRowCount].remove = remove;
		m_sendRowCount++;

		auto apply = [this, i, device, track, gain]() {
			master_mix_update_monitor_output(
				(i), device->currentData().toString().toUtf8()
					     .constData(),
				track->currentData().toInt(),
				gain->value() / 100.0f);
			scheduleSave();
		};
		connect(device,
			QOverload<int>::of(&QComboBox::currentIndexChanged), this,
			[apply](int) { apply(); });
		connect(track,
			QOverload<int>::of(&QComboBox::currentIndexChanged), this,
			[apply](int) { apply(); });
		connect(gain, QOverload<int>::of(&QSpinBox::valueChanged), this,
			[apply](int) { apply(); });
		connect(remove, &QPushButton::clicked, this, [this, i]() {
			if (master_mix_remove_monitor_output((size_t)i)) {
				rebuildSendRows();
				scheduleSave();
			}
		});
	}
	m_sendAddButton->setEnabled(count < MASTER_MIX_MAX_MONITOR_OUTPUTS);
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
	m_fader->setToolTip(obs_module_text("MasterAudioMix.FaderTip"));
	masterCol->addWidget(m_fader, 1);

	m_valueLabel = new QLabel("100%", this);
	m_valueLabel->setAlignment(Qt::AlignHCenter);
	masterCol->addWidget(m_valueLabel);

	m_meterValueLabel = new QLabel(this);
	m_meterValueLabel->setAlignment(Qt::AlignHCenter);
	m_meterValueLabel->setToolTip(obs_module_text("MasterAudioMix.MeterMode"));
	masterCol->addWidget(m_meterValueLabel);

	m_muteButton = new QPushButton(
		obs_module_text("MasterAudioMix.Mute"), this);
	m_muteButton->setCheckable(true);
	masterCol->addWidget(m_muteButton);

	m_monitorButton = new QPushButton(
		obs_module_text("MasterAudioMix.Monitor"), this);
	m_monitorButton->setCheckable(true);
	masterCol->addWidget(m_monitorButton);

	/* Cough (hold) and privacy mute (latch): a separate smooth dip stage.
	 * The indicator under the buttons stays visible while the dip is down,
	 * and the status line names it as well. */
	auto *dipButtonRow = new QHBoxLayout;
	dipButtonRow->setSpacing(4);
	m_coughButton = new QPushButton(
		obs_module_text("MasterAudioMix.Cough"), this);
	m_coughButton->setToolTip(
		obs_module_text("MasterAudioMix.CoughTip"));
	dipButtonRow->addWidget(m_coughButton);
	m_privacyButton = new QPushButton(
		obs_module_text("MasterAudioMix.Privacy"), this);
	m_privacyButton->setCheckable(true);
	m_privacyButton->setToolTip(
		obs_module_text("MasterAudioMix.PrivacyTip"));
	dipButtonRow->addWidget(m_privacyButton);
	masterCol->addLayout(dipButtonRow);
	m_dipLabel = new QLabel(this);
	m_dipLabel->setAlignment(Qt::AlignHCenter);
	m_dipLabel->setWordWrap(true);
	m_dipLabel->setStyleSheet(
		"color: #f0a020; font-weight: bold; font-size: 10px;");
	m_dipLabel->setVisible(false);
	masterCol->addWidget(m_dipLabel);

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
	m_limiterThreshold = new QDoubleSpinBox(this);
	m_limiterThreshold->setRange(-20.0, 0.0);
	m_limiterThreshold->setDecimals(1);
	m_limiterThreshold->setSingleStep(0.5);
	m_limiterThreshold->setSuffix(QStringLiteral(" dB"));
	m_limiterThreshold->setValue(-1.0);
	m_limiterRelease = new QSpinBox(this);
	m_limiterRelease->setRange(10, 1000);
	m_limiterRelease->setSingleStep(10);
	m_limiterRelease->setSuffix(QStringLiteral(" ms"));
	m_limiterRelease->setValue(100);

	/* Optional bus compressor, before the limiter. */
	m_compressorCheck = new QCheckBox(
		obs_module_text("MasterAudioMix.Compressor"), this);
	m_compressorCheck->setToolTip(
		obs_module_text("MasterAudioMix.CompressorTip"));
	m_compressorThreshold = new QDoubleSpinBox(this);
	m_compressorThreshold->setRange(-60.0, 0.0);
	m_compressorThreshold->setDecimals(1);
	m_compressorThreshold->setSingleStep(1.0);
	m_compressorThreshold->setSuffix(QStringLiteral(" dB"));
	m_compressorThreshold->setValue(-12.0);
	m_compressorRatio = new QDoubleSpinBox(this);
	m_compressorRatio->setRange(1.0, 20.0);
	m_compressorRatio->setDecimals(1);
	m_compressorRatio->setSingleStep(0.5);
	m_compressorRatio->setSuffix(QStringLiteral(":1"));
	m_compressorRatio->setValue(4.0);
	m_compressorAttack = new QSpinBox(this);
	m_compressorAttack->setRange(1, 200);
	m_compressorAttack->setSuffix(QStringLiteral(" ms"));
	m_compressorAttack->setValue(10);
	m_compressorRelease = new QSpinBox(this);
	m_compressorRelease->setRange(1, 2000);
	m_compressorRelease->setSingleStep(10);
	m_compressorRelease->setSuffix(QStringLiteral(" ms"));
	m_compressorRelease->setValue(200);

	/* Auto-ducking: lower one track while another (speech) track is loud. */
	m_duckCheck = new QCheckBox(
		obs_module_text("MasterAudioMix.Ducking"), this);
	m_duckCheck->setToolTip(
		obs_module_text("MasterAudioMix.DuckingTip"));
	m_duckTriggerCombo = new QComboBox(this);
	m_duckTargetCombo = new QComboBox(this);
	const QString trackWord =
		QString::fromUtf8(obs_module_text("MasterAudioMix.TrackLabel"));
	for (int i = 0; i < MASTER_MIX_MAX_TRACKS; i++) {
		const QString label = QString("%1 %2").arg(trackWord).arg(i + 1);
		m_duckTriggerCombo->addItem(label, i);
		m_duckTargetCombo->addItem(label, i);
	}
	m_duckTriggerCombo->setCurrentIndex(0);
	m_duckTargetCombo->setCurrentIndex(1);
	m_duckAmount = new QSpinBox(this);
	m_duckAmount->setRange(0, 30);
	m_duckAmount->setSuffix(QStringLiteral(" dB"));
	m_duckAmount->setValue(12);

	/* Cough / privacy dip settings: level (or full mute) and fade time. */
	auto *dipRow = new QHBoxLayout;
	dipRow->setSpacing(4);
	dipRow->addWidget(new QLabel(
		obs_module_text("MasterAudioMix.DipSettings"), this));
	m_dipLevelSpin = new QDoubleSpinBox(this);
	m_dipLevelSpin->setRange(MASTER_MIX_DIP_MIN_DB,
				 MASTER_MIX_DIP_MAX_DB);
	m_dipLevelSpin->setDecimals(0);
	m_dipLevelSpin->setSingleStep(1.0);
	m_dipLevelSpin->setSuffix(QStringLiteral(" dB"));
	m_dipLevelSpin->setValue(MASTER_MIX_DIP_DEFAULT_DB);
	m_dipLevelSpin->setToolTip(
		obs_module_text("MasterAudioMix.DipLevelTip"));
	dipRow->addWidget(m_dipLevelSpin);
	m_dipFullMuteCheck = new QCheckBox(
		obs_module_text("MasterAudioMix.DipFullMute"), this);
	m_dipFullMuteCheck->setToolTip(
		obs_module_text("MasterAudioMix.DipFullMuteTip"));
	dipRow->addWidget(m_dipFullMuteCheck);
	dipRow->addWidget(new QLabel(
		obs_module_text("MasterAudioMix.DipFade"), this));
	m_dipFadeSpin = new QSpinBox(this);
	m_dipFadeSpin->setRange((int)MASTER_MIX_DIP_MIN_FADE_MS,
				(int)MASTER_MIX_DIP_MAX_FADE_MS);
	m_dipFadeSpin->setSingleStep(10);
	m_dipFadeSpin->setSuffix(QStringLiteral(" ms"));
	m_dipFadeSpin->setValue((int)MASTER_MIX_DIP_DEFAULT_FADE_MS);
	m_dipFadeSpin->setToolTip(
		obs_module_text("MasterAudioMix.DipFadeTip"));
	dipRow->addWidget(m_dipFadeSpin);
	dipRow->addStretch(1);

	/* Parametric EQ: five fixed bands before the compressor and limiter. */
	m_eqCheck = new QCheckBox(
		obs_module_text("MasterAudioMix.EqHeader"), this);
	m_eqCheck->setToolTip(obs_module_text("MasterAudioMix.EqTip"));
	auto *eqGrid = new QGridLayout;
	eqGrid->setHorizontalSpacing(4);
	eqGrid->setVerticalSpacing(2);
	const QString eqBandEnableTip =
		obs_module_text("MasterAudioMix.EqBandEnableTip");
	const QString eqFrequencyTip =
		obs_module_text("MasterAudioMix.EqFrequencyTip");
	const QString eqGainTip =
		obs_module_text("MasterAudioMix.EqGainTip");
	const QString eqQTip = obs_module_text("MasterAudioMix.EqQTip");
	for (int i = 0; i < MASTER_MIX_EQ_BANDS; i++) {
		const enum master_mix_eq_band_type type =
			master_mix_eq_band_get_type(i);
		QString bandLabel;
		if (type == MASTER_MIX_EQ_LOW_SHELF)
			bandLabel = QString::fromUtf8(obs_module_text(
				"MasterAudioMix.EqBandLowShelf"));
		else if (type == MASTER_MIX_EQ_HIGH_SHELF)
			bandLabel = QString::fromUtf8(obs_module_text(
				"MasterAudioMix.EqBandHighShelf"));
		else
			bandLabel = QString::fromUtf8(obs_module_text(
				"MasterAudioMix.EqBandBell")).arg(i);
		eqGrid->addWidget(new QLabel(bandLabel, this), i, 0);

		m_eqBandEnabled[i] = new QCheckBox(this);
		m_eqBandEnabled[i]->setToolTip(eqBandEnableTip);
		m_eqBandEnabled[i]->setChecked(true);
		eqGrid->addWidget(m_eqBandEnabled[i], i, 1);

		m_eqBandFreq[i] = new QDoubleSpinBox(this);
		m_eqBandFreq[i]->setRange(MASTER_MIX_EQ_FREQ_MIN,
					  MASTER_MIX_EQ_FREQ_MAX);
		m_eqBandFreq[i]->setDecimals(0);
		m_eqBandFreq[i]->setSingleStep(10.0);
		m_eqBandFreq[i]->setSuffix(QStringLiteral(" Hz"));
		m_eqBandFreq[i]->setToolTip(eqFrequencyTip);
		eqGrid->addWidget(m_eqBandFreq[i], i, 2);

		m_eqBandGain[i] = new QDoubleSpinBox(this);
		m_eqBandGain[i]->setRange(MASTER_MIX_EQ_GAIN_MIN_DB,
					  MASTER_MIX_EQ_GAIN_MAX_DB);
		m_eqBandGain[i]->setDecimals(1);
		m_eqBandGain[i]->setSingleStep(0.5);
		m_eqBandGain[i]->setSuffix(QStringLiteral(" dB"));
		m_eqBandGain[i]->setToolTip(eqGainTip);
		eqGrid->addWidget(m_eqBandGain[i], i, 3);

		m_eqBandQ[i] = new QDoubleSpinBox(this);
		if (type == MASTER_MIX_EQ_BELL) {
			m_eqBandQ[i]->setRange(MASTER_MIX_EQ_Q_MIN,
					       MASTER_MIX_EQ_Q_MAX);
			m_eqBandQ[i]->setSingleStep(0.1);
		} else {
			m_eqBandQ[i]->setRange(MASTER_MIX_EQ_SLOPE_MIN,
					       MASTER_MIX_EQ_SLOPE_MAX);
			m_eqBandQ[i]->setSingleStep(0.05);
		}
		m_eqBandQ[i]->setDecimals(2);
		m_eqBandQ[i]->setPrefix(QStringLiteral("Q "));
		m_eqBandQ[i]->setToolTip(eqQTip);
		eqGrid->addWidget(m_eqBandQ[i], i, 4);
	}
	eqGrid->setColumnStretch(2, 1);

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
	m_monitorLoopWarning = new QLabel(this);
	m_monitorLoopWarning->setWordWrap(true);
	m_monitorLoopWarning->setStyleSheet(
		"color: #ff5c5c; font-weight: bold; font-size: 10px;");
	m_monitorLoopWarning->setVisible(false);

	/* Direct fixes for the monitoring loop: unchecking Monitor Master Bus
	 * ends it at once, and the settings button opens OBS Settings where the
	 * Monitoring Device lives. Shown only while monitoring closes the loop;
	 * a loop through the Output Device is fixed with the combo above. */
	m_monitorLoopActions = new QWidget(this);
	auto *loopActionsRow = new QHBoxLayout(m_monitorLoopActions);
	loopActionsRow->setContentsMargins(0, 0, 0, 0);
	loopActionsRow->setSpacing(4);
	m_loopDisableMonitorButton = new QPushButton(
		obs_module_text(
			"MasterAudioMix.MonitorLoopActionDisableMonitoring"),
		m_monitorLoopActions);
	m_loopDisableMonitorButton->setToolTip(obs_module_text(
		"MasterAudioMix.MonitorLoopActionDisableMonitoringTip"));
	loopActionsRow->addWidget(m_loopDisableMonitorButton);
	m_loopChangeDeviceButton = new QPushButton(
		obs_module_text(
			"MasterAudioMix.MonitorLoopActionChangeMonitoring"),
		m_monitorLoopActions);
	m_loopChangeDeviceButton->setToolTip(obs_module_text(
		"MasterAudioMix.MonitorLoopActionChangeMonitoringTip"));
	loopActionsRow->addWidget(m_loopChangeDeviceButton);
	loopActionsRow->addStretch(1);
	m_monitorLoopActions->setVisible(false);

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

	m_compressorLabel = new QLabel(this);
	m_compressorLabel->setStyleSheet(
		"color: #8ab4f8; font-weight: bold;");
	m_compressorLabel->setVisible(false);
	clipRow->addWidget(m_compressorLabel, 1);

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
		m_trackFaders[i] = new QSlider(Qt::Vertical, this);
		m_trackFaders[i]->setRange(0, 150);
		m_trackFaders[i]->setValue(100);
		m_trackFaders[i]->setMaximumWidth(18);
		m_trackFaders[i]->setMinimumHeight(48);
		m_trackFaders[i]->setToolTip(
			obs_module_text("MasterAudioMix.TrackFaderTip"));
		col->addWidget(m_trackFaders[i], 0, Qt::AlignHCenter);
		m_trackMuteButtons[i] = new QPushButton(
			obs_module_text("MasterAudioMix.TrackMute"), this);
		m_trackMuteButtons[i]->setCheckable(true);
		m_trackMuteButtons[i]->setFixedWidth(22);
		m_trackMuteButtons[i]->setToolTip(
			obs_module_text("MasterAudioMix.TrackMuteTip"));
		col->addWidget(m_trackMuteButtons[i], 0, Qt::AlignHCenter);
		tracksRow->addLayout(col, 1);
	}

	/* Preset row. */
	auto *presetRow = new QHBoxLayout;
	presetRow->setSpacing(4);
	presetRow->addWidget(new QLabel(
		obs_module_text("MasterAudioMix.Presets"), this));
	m_presetCombo = new QComboBox(this);
	presetRow->addWidget(m_presetCombo, 1);
	m_presetSaveButton = new QPushButton(
		obs_module_text("MasterAudioMix.PresetSave"), this);
	presetRow->addWidget(m_presetSaveButton);
	m_presetDeleteButton = new QPushButton(
		obs_module_text("MasterAudioMix.PresetDelete"), this);
	presetRow->addWidget(m_presetDeleteButton);

	/* Meter readout selector. */
	auto *meterRow = new QHBoxLayout;
	meterRow->setSpacing(4);
	meterRow->addWidget(new QLabel(
		obs_module_text("MasterAudioMix.MeterMode"), this));
	m_meterModeCombo = new QComboBox(this);
	m_meterModeCombo->addItem(
		obs_module_text("MasterAudioMix.MeterPeak"), 0);
	m_meterModeCombo->addItem(
		obs_module_text("MasterAudioMix.MeterRms"), 1);
	m_meterModeCombo->addItem(
		obs_module_text("MasterAudioMix.MeterLufs"), 2);
	meterRow->addWidget(m_meterModeCombo);
	meterRow->addStretch(1);

	/* Streaming loudness warning (short LUFS / true-peak target). */
	m_loudnessWarning = new QLabel(this);
	m_loudnessWarning->setWordWrap(true);
	m_loudnessWarning->setStyleSheet(
		"color: #f0a020; font-weight: bold; font-size: 10px;");
	m_loudnessWarning->setVisible(false);

	/* Limiter row with its two parameters. */
	auto *limiterRow = new QHBoxLayout;
	limiterRow->setSpacing(4);
	limiterRow->addWidget(m_limiterCheck);
	limiterRow->addWidget(new QLabel(
		obs_module_text("MasterAudioMix.Threshold"), this));
	limiterRow->addWidget(m_limiterThreshold);
	limiterRow->addWidget(new QLabel(
		obs_module_text("MasterAudioMix.Release"), this));
	limiterRow->addWidget(m_limiterRelease);
	limiterRow->addStretch(1);

	/* Compressor row. */
	auto *compressorRow = new QHBoxLayout;
	compressorRow->setSpacing(4);
	compressorRow->addWidget(m_compressorCheck);
	compressorRow->addWidget(new QLabel(
		obs_module_text("MasterAudioMix.Threshold"), this));
	compressorRow->addWidget(m_compressorThreshold);
	compressorRow->addWidget(new QLabel(
		obs_module_text("MasterAudioMix.Ratio"), this));
	compressorRow->addWidget(m_compressorRatio);
	compressorRow->addWidget(new QLabel(
		obs_module_text("MasterAudioMix.Attack"), this));
	compressorRow->addWidget(m_compressorAttack);
	compressorRow->addWidget(new QLabel(
		obs_module_text("MasterAudioMix.Release"), this));
	compressorRow->addWidget(m_compressorRelease);
	compressorRow->addStretch(1);

	/* Auto-ducking row. */
	auto *duckRow = new QHBoxLayout;
	duckRow->setSpacing(4);
	duckRow->addWidget(m_duckCheck);
	duckRow->addWidget(new QLabel(
		obs_module_text("MasterAudioMix.DuckingTrigger"), this));
	duckRow->addWidget(m_duckTriggerCombo);
	duckRow->addWidget(new QLabel(
		obs_module_text("MasterAudioMix.DuckingTarget"), this));
	duckRow->addWidget(m_duckTargetCombo);
	duckRow->addWidget(new QLabel(
		obs_module_text("MasterAudioMix.DuckingAmount"), this));
	duckRow->addWidget(m_duckAmount);
	duckRow->addStretch(1);

	/* Extra per-track monitor outputs. */
	auto *sendHeader = new QLabel(
		obs_module_text("MasterAudioMix.MonitorOutputs"), this);
	sendHeader->setToolTip(
		obs_module_text("MasterAudioMix.MonitorOutputTip"));
	m_sendRowsWidget = new QWidget(this);
	m_sendRowsLayout = new QVBoxLayout(m_sendRowsWidget);
	m_sendRowsLayout->setContentsMargins(0, 0, 0, 0);
	m_sendRowsLayout->setSpacing(4);
	m_sendAddButton = new QPushButton(
		obs_module_text("MasterAudioMix.MonitorOutputAdd"), this);

	/* Bus recorder: folder, WAV format and start/stop. The audio thread
	 * only copies the processed bus into the ring; the writer thread
	 * writes the file. */
	auto *recorderHeader = new QLabel(
		obs_module_text("MasterAudioMix.RecorderHeader"), this);
	recorderHeader->setToolTip(
		obs_module_text("MasterAudioMix.RecorderTip"));
	auto *recFolderRow = new QHBoxLayout;
	recFolderRow->setSpacing(4);
	recFolderRow->addWidget(new QLabel(
		obs_module_text("MasterAudioMix.RecorderFolder"), this));
	m_recordDirEdit = new QLineEdit(this);
	m_recordDirEdit->setToolTip(
		obs_module_text("MasterAudioMix.RecorderTip"));
	recFolderRow->addWidget(m_recordDirEdit, 1);
	m_recordBrowseButton = new QPushButton(
		obs_module_text("MasterAudioMix.RecorderBrowse"), this);
	recFolderRow->addWidget(m_recordBrowseButton);
	auto *recFormatRow = new QHBoxLayout;
	recFormatRow->setSpacing(4);
	recFormatRow->addWidget(new QLabel(
		obs_module_text("MasterAudioMix.RecorderFormat"), this));
	m_recordFormatCombo = new QComboBox(this);
	m_recordFormatCombo->addItem(
		obs_module_text("MasterAudioMix.RecorderFormatFloat"),
		MASTER_MIX_RECORD_FORMAT_FLOAT32);
	m_recordFormatCombo->addItem(
		obs_module_text("MasterAudioMix.RecorderFormatPcm24"),
		MASTER_MIX_RECORD_FORMAT_PCM24);
	m_recordFormatCombo->addItem(
		obs_module_text("MasterAudioMix.RecorderFormatPcm16"),
		MASTER_MIX_RECORD_FORMAT_PCM16);
	recFormatRow->addWidget(m_recordFormatCombo);
	recFormatRow->addStretch(1);
	m_recordButton = new QPushButton(
		obs_module_text("MasterAudioMix.RecorderStart"), this);
	m_recordButton->setToolTip(
		obs_module_text("MasterAudioMix.RecorderTip"));
	recFormatRow->addWidget(m_recordButton);

	/* Assemble. */
	auto *root = new QVBoxLayout(this);
	root->setSpacing(6);
	root->addLayout(presetRow);
	auto *topRow = new QHBoxLayout;
	topRow->setSpacing(8);
	topRow->addLayout(masterCol);
	topRow->addLayout(tracksRow, 1);
	root->addLayout(topRow, 1);
	root->addLayout(meterRow);
	root->addWidget(m_loudnessWarning);
	root->addLayout(deviceRow);
	root->addLayout(limiterRow);
	root->addLayout(compressorRow);
	root->addLayout(duckRow);
	root->addLayout(dipRow);
	root->addWidget(m_eqCheck);
	root->addLayout(eqGrid);
	root->addWidget(sendHeader);
	root->addWidget(m_sendRowsWidget);
	root->addWidget(m_sendAddButton);
	root->addWidget(recorderHeader);
	root->addLayout(recFolderRow);
	root->addLayout(recFormatRow);
	root->addWidget(m_trimCheck);
	root->addWidget(m_trimWarning);
	root->addWidget(m_monitorLoopWarning);
	root->addWidget(m_monitorLoopActions);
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
			master_mix_refresh_monitor_loop();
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
			master_mix_refresh_monitor_loop();
			refreshMonitorLoopWarning();
			scheduleSave();
		});
	connect(m_limiterCheck, &QCheckBox::toggled, this,
		[this](bool checked) {
			master_mix_set_limiter(checked);
			scheduleSave();
		});
	for (int i = 0; i < MASTER_MIX_MAX_TRACKS; i++) {
		connect(m_trackFaders[i], &QSlider::valueChanged, this,
			[this, i](int value) {
				master_mix_set_track_gain(i, value / 100.0f);
				scheduleSave();
			});
		connect(m_trackMuteButtons[i], &QPushButton::toggled, this,
			[this, i](bool checked) {
				master_mix_set_track_muted(i, checked);
				scheduleSave();
			});
	}
	auto limiterParamsChanged = [this]() {
		master_mix_set_limiter_params((float)m_limiterThreshold->value(),
					      (float)m_limiterRelease->value());
		scheduleSave();
	};
	connect(m_limiterThreshold,
		QOverload<double>::of(&QDoubleSpinBox::valueChanged), this,
		[limiterParamsChanged](double) { limiterParamsChanged(); });
	connect(m_limiterRelease,
		QOverload<int>::of(&QSpinBox::valueChanged), this,
		[limiterParamsChanged](int) { limiterParamsChanged(); });

	connect(m_compressorCheck, &QCheckBox::toggled, this,
		[this](bool checked) {
			master_mix_set_compressor(checked);
			scheduleSave();
		});
	auto compressorParamsChanged = [this]() {
		master_mix_set_compressor_params(
			(float)m_compressorThreshold->value(),
			(float)m_compressorRatio->value(),
			(float)m_compressorAttack->value(),
			(float)m_compressorRelease->value());
		scheduleSave();
	};
	connect(m_compressorThreshold,
		QOverload<double>::of(&QDoubleSpinBox::valueChanged), this,
		[compressorParamsChanged](double) { compressorParamsChanged(); });
	connect(m_compressorRatio,
		QOverload<double>::of(&QDoubleSpinBox::valueChanged), this,
		[compressorParamsChanged](double) { compressorParamsChanged(); });
	connect(m_compressorAttack,
		QOverload<int>::of(&QSpinBox::valueChanged), this,
		[compressorParamsChanged](int) { compressorParamsChanged(); });
	connect(m_compressorRelease,
		QOverload<int>::of(&QSpinBox::valueChanged), this,
		[compressorParamsChanged](int) { compressorParamsChanged(); });

	connect(m_duckCheck, &QCheckBox::toggled, this,
		[this](bool checked) {
			master_mix_set_ducking(checked);
			scheduleSave();
		});
	auto duckParamsChanged = [this]() {
		master_mix_set_ducking_params(
			m_duckTriggerCombo->currentData().toInt(),
			m_duckTargetCombo->currentData().toInt(),
			(float)m_duckAmount->value());
		scheduleSave();
	};
	connect(m_duckTriggerCombo,
		QOverload<int>::of(&QComboBox::currentIndexChanged), this,
		[duckParamsChanged](int) { duckParamsChanged(); });
	connect(m_duckTargetCombo,
		QOverload<int>::of(&QComboBox::currentIndexChanged), this,
		[duckParamsChanged](int) { duckParamsChanged(); });
	connect(m_duckAmount, QOverload<int>::of(&QSpinBox::valueChanged),
		this, [duckParamsChanged](int) { duckParamsChanged(); });

	/* Cough: held while the button is pressed; released also when the mouse
	 * is released outside the button (Qt grabs the mouse) or the window is
	 * deactivated. Privacy: latching. Neither state is saved. */
	connect(m_coughButton, &QPushButton::pressed, this, [this]() {
		master_mix_set_cough_held(true);
		refreshDipControls();
	});
	connect(m_coughButton, &QPushButton::released, this, [this]() {
		master_mix_set_cough_held(false);
		refreshDipControls();
	});
	connect(m_privacyButton, &QPushButton::toggled, this,
		[this](bool checked) {
			master_mix_set_privacy_latched(checked);
			refreshDipControls();
		});
	auto dipSettingsChanged = [this]() {
		const bool full = m_dipFullMuteCheck->isChecked();
		m_dipLevelSpin->setEnabled(!full);
		master_mix_set_dip_level((float)m_dipLevelSpin->value(), full);
		master_mix_set_dip_fade_ms((float)m_dipFadeSpin->value());
		scheduleSave();
	};
	connect(m_dipLevelSpin,
		QOverload<double>::of(&QDoubleSpinBox::valueChanged), this,
		[dipSettingsChanged](double) { dipSettingsChanged(); });
	connect(m_dipFullMuteCheck, &QCheckBox::toggled, this,
		[dipSettingsChanged](bool) { dipSettingsChanged(); });
	connect(m_dipFadeSpin, QOverload<int>::of(&QSpinBox::valueChanged),
		this, [dipSettingsChanged](int) { dipSettingsChanged(); });
	/* A held cough must not stay down when OBS loses focus (Alt-Tab) or
	 * another window (an OBS dialog, a floating dock) takes the focus:
	 * the key or mouse release may never reach us. */
	connect(qApp, &QGuiApplication::applicationStateChanged, this,
		[this](Qt::ApplicationState state) {
			if (state != Qt::ApplicationActive)
				releaseCough();
		});
	connect(qApp, &QGuiApplication::focusWindowChanged, this,
		[this](QWindow *focus) {
			const QWindow *own =
				window() ? window()->windowHandle() : nullptr;
			if (!focus || (own && focus != own))
				releaseCough();
		});

	connect(m_eqCheck, &QCheckBox::toggled, this,
		[this](bool checked) {
			master_mix_set_eq(checked);
			scheduleSave();
		});
	for (int i = 0; i < MASTER_MIX_EQ_BANDS; i++) {
		auto eqBandChanged = [this, i]() {
			master_mix_set_eq_band(
				i, m_eqBandEnabled[i]->isChecked(),
				(float)m_eqBandFreq[i]->value(),
				(float)m_eqBandGain[i]->value(),
				(float)m_eqBandQ[i]->value());
			scheduleSave();
		};
		connect(m_eqBandEnabled[i], &QCheckBox::toggled, this,
			[eqBandChanged](bool) { eqBandChanged(); });
		connect(m_eqBandFreq[i],
			QOverload<double>::of(&QDoubleSpinBox::valueChanged),
			this, [eqBandChanged](double) { eqBandChanged(); });
		connect(m_eqBandGain[i],
			QOverload<double>::of(&QDoubleSpinBox::valueChanged),
			this, [eqBandChanged](double) { eqBandChanged(); });
		connect(m_eqBandQ[i],
			QOverload<double>::of(&QDoubleSpinBox::valueChanged),
			this, [eqBandChanged](double) { eqBandChanged(); });
	}

	connect(m_meterModeCombo,
		QOverload<int>::of(&QComboBox::currentIndexChanged), this,
		[this](int index) {
			master_mix_set_meter_mode(index);
			scheduleSave();
		});

	connect(m_presetCombo,
		QOverload<int>::of(&QComboBox::currentIndexChanged), this,
		[this](int index) {
			if (index >= 0) {
				master_mix_apply_preset((size_t)index);
				refreshControls();
				scheduleSave();
			}
		});
	connect(m_presetSaveButton, &QPushButton::clicked, this, [this]() {
		bool ok = false;
		const QString name = QInputDialog::getText(
			this,
			QString::fromUtf8(obs_module_text(
				"MasterAudioMix.PresetSaveTitle")),
			QString::fromUtf8(obs_module_text(
				"MasterAudioMix.PresetSaveLabel")),
			QLineEdit::Normal, QString(), &ok);
		if (!ok || name.trimmed().isEmpty())
			return;
		if (master_mix_save_preset(name.trimmed().toUtf8().constData())) {
			rebuildPresetCombo();
			scheduleSave();
		} else {
			QMessageBox::warning(
				this,
				QString::fromUtf8(obs_module_text(
					"MasterAudioMix.PresetSaveTitle")),
				QString::fromUtf8(obs_module_text(
					"MasterAudioMix.PresetSaveFailed")));
		}
	});
	connect(m_presetDeleteButton, &QPushButton::clicked, this, [this]() {
		const int index = m_presetCombo->currentIndex();
		if (index < 0)
			return;
		if (master_mix_delete_preset((size_t)index)) {
			rebuildPresetCombo();
			refreshControls();
			scheduleSave();
		}
	});
	connect(m_sendAddButton, &QPushButton::clicked, this, [this]() {
		if (master_mix_add_monitor_output("", 0, 1.0f)) {
			rebuildSendRows();
			scheduleSave();
		}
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
	connect(m_recordBrowseButton, &QPushButton::clicked, this, [this]() {
		const QString start = m_recordDirEdit->text().trimmed();
		const QString dir = QFileDialog::getExistingDirectory(
			this,
			QString::fromUtf8(obs_module_text(
				"MasterAudioMix.RecorderBrowseTitle")),
			start);
		if (dir.isEmpty())
			return;
		m_recordDirEdit->setText(dir);
		master_mix_set_record_dir(dir.toUtf8().constData());
		scheduleSave();
	});
	connect(m_recordDirEdit, &QLineEdit::editingFinished, this, [this]() {
		if (master_mix_is_recording())
			return;
		const QString dir = m_recordDirEdit->text().trimmed();
		master_mix_set_record_dir(dir.toUtf8().constData());
		scheduleSave();
	});
	connect(m_recordFormatCombo,
		QOverload<int>::of(&QComboBox::currentIndexChanged), this,
		[this](int index) {
			master_mix_set_record_format(
				m_recordFormatCombo->itemData(index).toInt());
			scheduleSave();
		});
	connect(m_recordButton, &QPushButton::clicked, this, [this]() {
		if (master_mix_is_recording()) {
			master_mix_record_stop();
		} else {
			const QString dir = m_recordDirEdit->text().trimmed();
			master_mix_set_record_dir(dir.toUtf8().constData());
			master_mix_record_start();
		}
		updateRecorderControls();
	});
	/* The warning's actions act through the controls: unchecking the monitor
	 * button runs its handler (core state, loop check, save), so the warning
	 * clears through the same path as a manual click. The settings call can
	 * return after the user changed the device; recheck right away, and the
	 * timer also catches it when the dialog is modeless. */
	connect(m_loopDisableMonitorButton, &QPushButton::clicked, this,
		[this]() { m_monitorButton->setChecked(false); });
	connect(m_loopChangeDeviceButton, &QPushButton::clicked, this, [this]() {
		openOBSSettings();
		master_mix_refresh_monitor_loop();
		refreshMonitorLoopWarning();
	});

	/* Initial state from the core.
	 *
	 * The handlers above must not run here: they call scheduleSave(),
	 * and this block executes before m_saveTimer exists. Blocked, so no
	 * handler can observe a half-constructed dock. */
	{
		const QSignalBlocker blockMute(m_muteButton);
		const QSignalBlocker blockMonitor(m_monitorButton);
		const QSignalBlocker blockCough(m_coughButton);
		const QSignalBlocker blockPrivacy(m_privacyButton);
		const QSignalBlocker blockDipLevel(m_dipLevelSpin);
		const QSignalBlocker blockDipFull(m_dipFullMuteCheck);
		const QSignalBlocker blockDipFade(m_dipFadeSpin);
		const QSignalBlocker blockTrim(m_trimCheck);
		const QSignalBlocker blockLimiter(m_limiterCheck);
		const QSignalBlocker blockLimiterThreshold(m_limiterThreshold);
		const QSignalBlocker blockLimiterRelease(m_limiterRelease);
		const QSignalBlocker blockCompressor(m_compressorCheck);
		const QSignalBlocker blockCompressorThreshold(m_compressorThreshold);
		const QSignalBlocker blockCompressorRatio(m_compressorRatio);
		const QSignalBlocker blockCompressorAttack(m_compressorAttack);
		const QSignalBlocker blockCompressorRelease(m_compressorRelease);
		const QSignalBlocker blockDuck(m_duckCheck);
		const QSignalBlocker blockDuckTrigger(m_duckTriggerCombo);
		const QSignalBlocker blockDuckTarget(m_duckTargetCombo);
		const QSignalBlocker blockDuckAmount(m_duckAmount);
		const QSignalBlocker blockMeterMode(m_meterModeCombo);
		const QSignalBlocker blockRecDir(m_recordDirEdit);
		const QSignalBlocker blockRecFormat(m_recordFormatCombo);
		const QSignalBlocker blockEq(m_eqCheck);

		setMasterGainValue(
			m_fader, m_valueLabel,
			(int)std::lround(master_mix_get_gain() * 100.0f));
		setMonitorVolumeValue(
			m_monitorSlider, m_monitorValueLabel,
			(int)std::lround(master_mix_get_monitor_gain() * 100.0f));
		m_muteButton->setChecked(master_mix_get_muted());
		m_monitorButton->setChecked(master_mix_get_monitoring());
		float dip_db = MASTER_MIX_DIP_DEFAULT_DB;
		bool dip_full = false;
		master_mix_get_dip_level(&dip_db, &dip_full);
		m_dipLevelSpin->setValue((double)dip_db);
		m_dipFullMuteCheck->setChecked(dip_full);
		m_dipLevelSpin->setEnabled(!dip_full);
		m_dipFadeSpin->setValue(
			(int)std::lround(master_mix_get_dip_fade_ms()));
		m_limiterCheck->setChecked(master_mix_get_limiter());
		m_trimCheck->setChecked(master_mix_get_trim_mode());
		m_trimWarning->setVisible(master_mix_get_trim_mode());

		float limiter_threshold = -1.0f, limiter_release = 100.0f;
		master_mix_get_limiter_params(&limiter_threshold, &limiter_release);
		m_limiterThreshold->setValue((double)limiter_threshold);
		m_limiterRelease->setValue((int)std::lround(limiter_release));
		for (int i = 0; i < MASTER_MIX_MAX_TRACKS; i++) {
			const QSignalBlocker blockTrackFader(m_trackFaders[i]);
			const QSignalBlocker blockTrackMute(m_trackMuteButtons[i]);
			m_trackFaders[i]->setValue((int)std::lround(
				master_mix_get_track_gain(i) * 100.0f));
			m_trackMuteButtons[i]->setChecked(
				master_mix_get_track_muted(i));
		}
		m_compressorCheck->setChecked(master_mix_get_compressor());
		float c_thresh = -12.0f, c_ratio = 4.0f, c_attack = 10.0f,
		      c_release = 200.0f;
		master_mix_get_compressor_params(&c_thresh, &c_ratio, &c_attack,
						&c_release);
		m_compressorThreshold->setValue((double)c_thresh);
		m_compressorRatio->setValue((double)c_ratio);
		m_compressorAttack->setValue((int)std::lround(c_attack));
		m_compressorRelease->setValue((int)std::lround(c_release));
		m_duckCheck->setChecked(master_mix_get_ducking());
		int d_trigger = 0, d_target = 1;
		float d_amount = 12.0f;
		master_mix_get_ducking_params(&d_trigger, &d_target, &d_amount);
		m_duckTriggerCombo->setCurrentIndex(
			m_duckTriggerCombo->findData(d_trigger));
		m_duckTargetCombo->setCurrentIndex(
			m_duckTargetCombo->findData(d_target));
		m_duckAmount->setValue((int)std::lround(d_amount));
		m_eqCheck->setChecked(master_mix_get_eq());
		for (int i = 0; i < MASTER_MIX_EQ_BANDS; i++) {
			const QSignalBlocker blockBandEnabled(m_eqBandEnabled[i]);
			const QSignalBlocker blockFreq(m_eqBandFreq[i]);
			const QSignalBlocker blockGain(m_eqBandGain[i]);
			const QSignalBlocker blockQ(m_eqBandQ[i]);
			bool band_enabled = false;
			float band_freq = 0.0f, band_gain = 0.0f, band_q = 0.0f;
			master_mix_get_eq_band(i, &band_enabled, &band_freq,
					       &band_gain, &band_q);
			m_eqBandEnabled[i]->setChecked(band_enabled);
			m_eqBandFreq[i]->setValue((double)band_freq);
			m_eqBandGain[i]->setValue((double)band_gain);
			m_eqBandQ[i]->setValue((double)band_q);
		}
		m_meterModeCombo->setCurrentIndex(master_mix_get_meter_mode());
		QString recDir = QString::fromUtf8(master_mix_get_record_dir());
		if (recDir.isEmpty()) {
			const QString movies =
				QStandardPaths::writableLocation(
					QStandardPaths::MoviesLocation);
			if (!movies.isEmpty())
				recDir = movies;
		}
		m_recordDirEdit->setText(recDir);
		m_recordDirEdit->setCursorPosition(0);
		m_recordFormatCombo->setCurrentIndex(
			m_recordFormatCombo->findData(
				master_mix_get_record_format()));
	}
	updateRecorderControls();

	rebuildPresetCombo();
	rebuildSendRows();
	refreshDipControls();
	m_revision = master_mix_get_revision();

	/* Initial track names from OBS' profile (falls back to "Track N"). */
	refreshTrackLabels();

	/* The loop check belongs to the core; run it once so a loop that is
	 * already there is shown without waiting for the timer. */
	master_mix_refresh_monitor_loop();
	refreshMonitorLoopWarning();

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
 *   SAVE_FAILED            detail      = settings file path
 *   RECORDER_ACTIVE        detail      = active WAV file path
 *   RECORDER_FOLDER_MISSING detail     = configured folder
 *   RECORDER_OPEN_FAILED   detail      = attempted file path
 *   RECORDER_WRITE_FAILED  detail      = active file path
 *   RECORDER_SIZE_LIMIT    detail      = active file path */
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
	case MASTER_MIX_STATUS_MESSAGE_RECORDER_ACTIVE:
		return text("MasterAudioMix.StatusRecorderActive")
			.arg(QString::fromUtf8(status.detail));
	case MASTER_MIX_STATUS_MESSAGE_RECORDER_FOLDER_MISSING:
		return text("MasterAudioMix.StatusRecorderFolderMissing")
			.arg(QString::fromUtf8(status.detail));
	case MASTER_MIX_STATUS_MESSAGE_RECORDER_OPEN_FAILED:
		return text("MasterAudioMix.StatusRecorderOpenFailed")
			.arg(QString::fromUtf8(status.detail));
	case MASTER_MIX_STATUS_MESSAGE_RECORDER_WRITE_FAILED:
		return text("MasterAudioMix.StatusRecorderWriteFailed")
			.arg(QString::fromUtf8(status.detail));
	case MASTER_MIX_STATUS_MESSAGE_RECORDER_SIZE_LIMIT:
		return text("MasterAudioMix.StatusRecorderSizeLimit")
			.arg(QString::fromUtf8(status.detail));
	case MASTER_MIX_STATUS_MESSAGE_NONE:
		break;
	}

	return QString();
}

void MasterMixDock::refresh()
{
	/* A hotkey, a preset or a profile change can move controls behind the
	 * dock's back; the core bumps a revision counter for each change. */
	const unsigned revision = master_mix_get_revision();
	if (revision != m_revision) {
		m_revision = revision;
		refreshControls();
	}

	/* Keep the recorder button and the locked folder/format fields in sync
	 * with the core (a failed recording stops itself in the device timer). */
	const bool recordingNow = master_mix_is_recording();
	if (recordingNow != m_recorderActiveShown)
		updateRecorderControls();

	struct master_mix_levels levels;
	master_mix_get_levels(&levels);
	/* A hotkey release or a window change can end the cough dip without a
	 * dock click; keep the buttons and the active-dip label in sync. */
	if (levels.dip_down != m_dipShownDown)
		refreshDipControls();

	const int mode = master_mix_get_meter_mode();
	float shown = levels.peak;
	QString readout;
	if (mode == 1) {
		shown = levels.rms;
		readout = QString::fromUtf8(
			obs_module_text("MasterAudioMix.MeterReadoutRms"))
				  .arg(dbOf(levels.rms), 0, 'f', 1);
	} else if (mode == 2) {
		const bool measured = levels.short_lufs > -100.0f;
		shown = measured
				? std::pow(10.0f, levels.short_lufs / 20.0f)
				: 0.0f;
		readout = measured
				  ? QString::fromUtf8(obs_module_text(
					    "MasterAudioMix.MeterReadoutLufs"))
					    .arg(levels.short_lufs, 0, 'f', 1)
				  : QString::fromUtf8(obs_module_text(
					    "MasterAudioMix.MeterReadoutLufsSilent"));
	} else {
		readout = QString::fromUtf8(
			obs_module_text("MasterAudioMix.MeterReadoutPeak"))
				  .arg(dbOf(levels.peak), 0, 'f', 1);
	}
	m_masterMeter->setPeak(shown);
	m_masterMeter->setPeakHold(mode == 0 ? levels.peak_hold : shown);
	m_masterMeter->setClipping(levels.clipping);
	m_meterValueLabel->setText(readout);

	const unsigned loudness_warn = master_mix_loudness_warning(
		levels.short_lufs, levels.true_peak);
	if (loudness_warn) {
		m_loudnessWarning->setText(
			QString::fromUtf8(obs_module_text(
				"MasterAudioMix.LoudnessWarning"))
				.arg(levels.short_lufs, 0, 'f', 1)
				.arg(master_mix_loudness_linear_to_db(
					     levels.true_peak),
				     0, 'f', 1));
		m_loudnessWarning->setVisible(true);
	} else {
		m_loudnessWarning->setVisible(false);
	}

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
	if (levels.compressor_reduction >= 0.1f) {
		m_compressorLabel->setText(
			QString::fromUtf8(obs_module_text(
				"MasterAudioMix.CompressorActive"))
				.arg(levels.compressor_reduction, 0, 'f', 1));
		m_compressorLabel->setVisible(true);
	} else {
		m_compressorLabel->setVisible(false);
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
	const bool has_status = master_mix_get_status(&status);
	QString text;
	const char *colour = "#8ab4f8";
	bool dismissible = false;
	if (has_status) {
		text = statusMessageText(status);
		colour = status.kind == MASTER_MIX_STATUS_ERROR
				 ? "#ff5c5c"
				 : status.kind == MASTER_MIX_STATUS_WARNING
					   ? "#f0a020"
					   : "#8ab4f8";
		/* The active recording cannot be dismissed; stopping it in the
		 * recorder row is what removes this line. */
		dismissible =
			status.message != MASTER_MIX_STATUS_MESSAGE_RECORDER_ACTIVE;
	}
	/* The active recording stays visible while another message (device
	 * warning, save error, ...) is shown; it is read from the recorder
	 * state, so clearing or replacing that message cannot hide the path. */
	if (recordingNow &&
	    (!has_status ||
	     status.message != MASTER_MIX_STATUS_MESSAGE_RECORDER_ACTIVE)) {
		const QString recording = QString::fromUtf8(obs_module_text(
			"MasterAudioMix.StatusRecorderActive"))
					   .arg(QString::fromUtf8(
						   master_mix_get_record_path()));
		text = text.isEmpty()
			       ? recording
			       : recording + QStringLiteral("\n") + text;
	}
	/* A held cough dip or a latched privacy mute stays in the status line
	 * while it is down, even when another message is shown, and says that
	 * OBS' stream/recording is unaffected unless Trim All Sources is on. */
	if (levels.dip_down) {
		const QString dip = QString::fromUtf8(obs_module_text(
			levels.dip_privacy
				? "MasterAudioMix.StatusPrivacyActive"
				: "MasterAudioMix.StatusCoughActive"));
		text = text.isEmpty()
			       ? dip
			       : dip + QStringLiteral("\n") + text;
		if (!has_status)
			colour = "#f0a020";
	}
	if (!text.isEmpty()) {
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
			m_statusLabel->setStyleSheet(
				QString("color: %1; font-weight: bold;")
					.arg(colour));
		}
		m_statusLabel->setVisible(true);
		m_statusClose->setVisible(dismissible);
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
 * Desktop Audio source records. The check itself lives in the core and runs
 * on the plugin's timer, so it also works with the dock closed; this only
 * renders the result. Both paths are checked: OBS monitoring (the profile's
 * Monitoring Device) and the direct output device. The text names the source
 * and the device and tells the user which setting to change for the path
 * that closes the loop. */
void MasterMixDock::refreshMonitorLoopWarning()
{
	struct master_mix_monitor_loop loop;
	const bool active = master_mix_get_monitor_loop(&loop);
	const unsigned actions =
		active ? master_mix_device_loop_actions(loop.paths) : 0;

	if (active) {
		const char *key = "MasterAudioMix.MonitorLoopWarning";
		if (loop.paths == (MASTER_MIX_LOOP_PATH_MONITORING |
				   MASTER_MIX_LOOP_PATH_OUTPUT))
			key = "MasterAudioMix.MonitorLoopWarningBoth";
		else if (loop.paths & MASTER_MIX_LOOP_PATH_OUTPUT)
			key = "MasterAudioMix.MonitorLoopWarningOutput";
		else if (loop.paths & MASTER_MIX_LOOP_PATH_SEND)
			key = "MasterAudioMix.MonitorLoopWarningSend";
		QString device = QString::fromUtf8(loop.device);
		/* Unresolved "default" is a placeholder, not a device name. */
		if (device.compare(QStringLiteral("default"),
				   Qt::CaseInsensitive) == 0)
			device = QString::fromUtf8(
				obs_module_text("MasterAudioMix.OutputDeviceDefault"));
		m_monitorLoopWarning->setText(
			QString::fromUtf8(obs_module_text(key))
				.arg(QString::fromUtf8(loop.source))
				.arg(device));
	}
	if (active != m_monitorLoopWarning->isVisible())
		m_monitorLoopWarning->setVisible(active);

	const bool showDisable = (actions &
				  MASTER_MIX_LOOP_ACTION_DISABLE_MONITORING) != 0;
	const bool showChange = (actions &
				 MASTER_MIX_LOOP_ACTION_CHANGE_MONITORING_DEVICE) != 0;
	m_loopDisableMonitorButton->setVisible(showDisable);
	m_loopChangeDeviceButton->setVisible(showChange);
	m_monitorLoopActions->setVisible(showDisable || showChange);
}

/* Re-reads the controls from the core after a profile switch. The core
 * already holds the new values, so the widgets only have to catch up.
 * Signals stay blocked: the handlers would call the same setters with the
 * same values and then queue a save of a profile that is already
 * correct. */
void MasterMixDock::refreshControls()
{
	const QSignalBlocker blockMute(m_muteButton);
	const QSignalBlocker blockCough(m_coughButton);
	const QSignalBlocker blockPrivacy(m_privacyButton);
	const QSignalBlocker blockDipLevel(m_dipLevelSpin);
	const QSignalBlocker blockDipFull(m_dipFullMuteCheck);
	const QSignalBlocker blockDipFade(m_dipFadeSpin);
	const QSignalBlocker blockTrim(m_trimCheck);
	const QSignalBlocker blockLimiter(m_limiterCheck);
	const QSignalBlocker blockLimiterThreshold(m_limiterThreshold);
	const QSignalBlocker blockLimiterRelease(m_limiterRelease);
	const QSignalBlocker blockCompressor(m_compressorCheck);
	const QSignalBlocker blockCompressorThreshold(m_compressorThreshold);
	const QSignalBlocker blockCompressorRatio(m_compressorRatio);
	const QSignalBlocker blockCompressorAttack(m_compressorAttack);
	const QSignalBlocker blockCompressorRelease(m_compressorRelease);
	const QSignalBlocker blockDuck(m_duckCheck);
	const QSignalBlocker blockDuckTrigger(m_duckTriggerCombo);
	const QSignalBlocker blockDuckTarget(m_duckTargetCombo);
	const QSignalBlocker blockDuckAmount(m_duckAmount);
	const QSignalBlocker blockMeterMode(m_meterModeCombo);
	const QSignalBlocker blockRecDir(m_recordDirEdit);
	const QSignalBlocker blockRecFormat(m_recordFormatCombo);
	const QSignalBlocker blockEq(m_eqCheck);

	setMasterGainValue(m_fader, m_valueLabel,
			   (int)std::lround(master_mix_get_gain() * 100.0f));
	setMonitorVolumeValue(m_monitorSlider, m_monitorValueLabel,
			      (int)std::lround(master_mix_get_monitor_gain() *
					       100.0f));
	m_muteButton->setChecked(master_mix_get_muted());
	m_monitorButton->setChecked(master_mix_get_monitoring());
	float dip_db = MASTER_MIX_DIP_DEFAULT_DB;
	bool dip_full = false;
	master_mix_get_dip_level(&dip_db, &dip_full);
	m_dipLevelSpin->setValue((double)dip_db);
	m_dipFullMuteCheck->setChecked(dip_full);
	m_dipLevelSpin->setEnabled(!dip_full);
	m_dipFadeSpin->setValue(
		(int)std::lround(master_mix_get_dip_fade_ms()));
	m_limiterCheck->setChecked(master_mix_get_limiter());

	float limiter_threshold = -1.0f, limiter_release = 100.0f;
	master_mix_get_limiter_params(&limiter_threshold, &limiter_release);
	m_limiterThreshold->setValue((double)limiter_threshold);
	m_limiterRelease->setValue((int)std::lround(limiter_release));
	for (int i = 0; i < MASTER_MIX_MAX_TRACKS; i++) {
		const QSignalBlocker blockTrackFader(m_trackFaders[i]);
		const QSignalBlocker blockTrackMute(m_trackMuteButtons[i]);
		m_trackFaders[i]->setValue((int)std::lround(
			master_mix_get_track_gain(i) * 100.0f));
		m_trackMuteButtons[i]->setChecked(
			master_mix_get_track_muted(i));
	}
	m_compressorCheck->setChecked(master_mix_get_compressor());
	float c_thresh = -12.0f, c_ratio = 4.0f, c_attack = 10.0f,
	      c_release = 200.0f;
	master_mix_get_compressor_params(&c_thresh, &c_ratio, &c_attack,
						&c_release);
	m_compressorThreshold->setValue((double)c_thresh);
	m_compressorRatio->setValue((double)c_ratio);
	m_compressorAttack->setValue((int)std::lround(c_attack));
	m_compressorRelease->setValue((int)std::lround(c_release));
	m_duckCheck->setChecked(master_mix_get_ducking());
	int d_trigger = 0, d_target = 1;
	float d_amount = 12.0f;
	master_mix_get_ducking_params(&d_trigger, &d_target, &d_amount);
	m_duckTriggerCombo->setCurrentIndex(
		m_duckTriggerCombo->findData(d_trigger));
	m_duckTargetCombo->setCurrentIndex(
		m_duckTargetCombo->findData(d_target));
	m_duckAmount->setValue((int)std::lround(d_amount));
	m_eqCheck->setChecked(master_mix_get_eq());
	for (int i = 0; i < MASTER_MIX_EQ_BANDS; i++) {
		const QSignalBlocker blockBandEnabled(m_eqBandEnabled[i]);
		const QSignalBlocker blockFreq(m_eqBandFreq[i]);
		const QSignalBlocker blockGain(m_eqBandGain[i]);
		const QSignalBlocker blockQ(m_eqBandQ[i]);
		bool band_enabled = false;
		float band_freq = 0.0f, band_gain = 0.0f, band_q = 0.0f;
		master_mix_get_eq_band(i, &band_enabled, &band_freq,
				       &band_gain, &band_q);
		m_eqBandEnabled[i]->setChecked(band_enabled);
		m_eqBandFreq[i]->setValue((double)band_freq);
		m_eqBandGain[i]->setValue((double)band_gain);
		m_eqBandQ[i]->setValue((double)band_q);
	}
	m_meterModeCombo->setCurrentIndex(master_mix_get_meter_mode());

	QString recDir = QString::fromUtf8(master_mix_get_record_dir());
	if (recDir.isEmpty()) {
		const QString movies = QStandardPaths::writableLocation(
			QStandardPaths::MoviesLocation);
		if (!movies.isEmpty())
			recDir = movies;
	}
	m_recordDirEdit->setText(recDir);
	m_recordDirEdit->setCursorPosition(0);
	m_recordFormatCombo->setCurrentIndex(
		m_recordFormatCombo->findData(master_mix_get_record_format()));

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

	rebuildPresetCombo();
	rebuildSendRows();
	m_revision = master_mix_get_revision();

	/* The check belongs to the core; refresh it for the new profile so the
	 * warning follows the monitoring and output settings right away. */
	master_mix_refresh_monitor_loop();
	refreshMonitorLoopWarning();
	refreshDipControls();
	updateRecorderControls();
}

/* Syncs the cough/privacy buttons and the active-dip label with the core.
 * Signals stay blocked: a hotkey change must not queue a save. */
void MasterMixDock::refreshDipControls()
{
	const bool held = master_mix_get_cough_held();
	const bool privacy = master_mix_get_privacy_latched();
	{
		const QSignalBlocker blockPrivacy(m_privacyButton);
		m_privacyButton->setChecked(privacy);
	}
	QString text;
	if (privacy)
		text = QString::fromUtf8(obs_module_text(
			"MasterAudioMix.DipIndicatorPrivacy"));
	else if (held)
		text = QString::fromUtf8(obs_module_text(
			"MasterAudioMix.DipIndicatorCough"));
	if (text != m_dipLabel->text())
		m_dipLabel->setText(text);
	m_dipShownDown = held || privacy;
	m_dipLabel->setVisible(m_dipShownDown);
}

void MasterMixDock::releaseCough()
{
	if (!master_mix_get_cough_held())
		return;
	master_mix_set_cough_held(false);
	refreshDipControls();
}

void MasterMixDock::hideEvent(QHideEvent *event)
{
	releaseCough();
	QWidget::hideEvent(event);
}

/* Reflects the recorder state in the button and locks the folder/format
 * fields while a recording runs (the active file keeps its original settings). */
void MasterMixDock::updateRecorderControls()
{
	const bool recording = master_mix_is_recording();
	m_recorderActiveShown = recording;
	m_recordButton->setText(QString::fromUtf8(obs_module_text(
		recording ? "MasterAudioMix.RecorderStop"
			  : "MasterAudioMix.RecorderStart")));
	m_recordDirEdit->setEnabled(!recording);
	m_recordBrowseButton->setEnabled(!recording);
	m_recordFormatCombo->setEnabled(!recording);
}

void MasterMixDock::scheduleSave()
{
	/* Every call follows a change the dock itself made: consume the core's
	 * revision here so the 30 Hz refresh does not mistake it for an external
	 * change (hotkey, profile) and rebuild controls the user is editing. */
	m_revision = master_mix_get_revision();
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

extern "C" void master_mix_dock_refresh_dip(void)
{
	if (s_dock)
		s_dock->refreshDipControls();
}
