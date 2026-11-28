#include "video-player.h"
#include <QAudioOutput>
#include <QFileInfo>
#include <QMediaPlayer>
#include <QProcess>
#include <QStandardPaths>
#include <QDir>
#include <QFile>
#include <QMessageBox>
#include <QSettings>
#include <QStyle>
#include <QTime>
#include <QUrl>
#include <QVideoWidget>
#include "ui_video-player.h"


VideoPlayer::VideoPlayer(QSettings *settings, QWidget *parent)
	: Player(parent), ui(new Ui::VideoPlayer), m_settings(settings)
{
	ui->setupUi(this);

	m_supportedFormats << "mp4" << "flv" << "webm";

	m_videoWidget = new QVideoWidget(this);
	ui->verticalLayout->insertWidget(0, m_videoWidget);
	ui->verticalLayout->setStretch(0, 1);
	m_audioOutput = new QAudioOutput(this);
	m_mediaPlayer = new QMediaPlayer(this);
	m_mediaPlayer->setVideoOutput(m_videoWidget);
	m_mediaPlayer->setAudioOutput(m_audioOutput);
	m_mediaPlayer->setLoops(QMediaPlayer::Infinite);

	if (m_settings->value("Viewer/showVideoPlayerControls", true).toBool()) {
		// TODO QT6 m_mediaPlayer->setNotifyInterval(50);

		ui->buttonPlayPause->setIcon(style()->standardIcon(QStyle::SP_MediaPause));
		connect(m_mediaPlayer, &QMediaPlayer::durationChanged, this, &VideoPlayer::durationChanged);
		connect(m_mediaPlayer, &QMediaPlayer::positionChanged, this, &VideoPlayer::positionChanged);
		connect(ui->sliderVolume, &QSlider::valueChanged, [&](int value) {
			m_audioOutput->setVolume(float(value) / 100);
		});
	} else {
		ui->controls->hide();
	}

	ui->sliderVolume->setValue(m_settings->value("Viewer/Video/Volume", 100).toInt());
}

VideoPlayer::~VideoPlayer()
{
	m_settings->setValue("Viewer/Video/Volume", ui->sliderVolume->value());

	unload();

	// Fix for weird Linux crash (issue #2190)
	ui->verticalLayout->removeWidget(m_videoWidget);
	m_videoWidget->setParent(nullptr);
	m_videoWidget->deleteLater();

	delete ui;
}


bool VideoPlayer::supports(const QString &file)
{
	const QString ext = QFileInfo(file).suffix().toLower();
	return m_supportedFormats.contains(ext);
}

void VideoPlayer::load(const QString &file)
{
	if (m_settings->value("Viewer/forceMpv", false).toBool()) {
		QStringList args;
		const QString input = m_settings->value("Viewer/mpvInput").toString().trimmed();
		if (!input.isEmpty()) args << "--input-conf=" + input;
		args << "--" << file;
		QProcess::startDetached(m_settings->value("Viewer/mpvPath", "mpv").toString(), args);
		return;
	}
	m_mediaPlayer->setSource(QUrl::fromLocalFile(file));
	positionChanged(0);

	m_mediaPlayer->play();
}

void VideoPlayer::loadStream(const QString &url, const QString &targetPath)
{
	const QString mpvPath = m_settings->value("Viewer/mpvPath", "mpv").toString().trimmed();
	if (mpvPath.isEmpty()) return;

	const QString scriptDirectory = QStandardPaths::writableLocation(QStandardPaths::AppDataLocation) + "/mpv";
	if (!QDir().mkpath(scriptDirectory)) return;
	const QString scriptPath = scriptDirectory + "/streamsave.lua";
	QFile source(":/mpv/streamsave.lua");
	if (!source.open(QIODevice::ReadOnly)) return;
	const QByteArray script = source.readAll();
	QFile output(scriptPath);
	if (!output.open(QIODevice::WriteOnly | QIODevice::Truncate) || output.write(script) != script.size()) return;

	const QFileInfo target(targetPath);
	QDir().mkpath(target.absolutePath());
	QString streamTitle = target.completeBaseName();
	QString outputPath = target.absoluteFilePath();
	for (int suffix = 1; QFile::exists(outputPath); ++suffix) {
		streamTitle = target.completeBaseName() + QStringLiteral("-") + QString::number(suffix);
		outputPath = target.absolutePath() + QDir::separator() + streamTitle + QStringLiteral(".") + target.suffix();
	}
	const auto mpvSubOption = [](const QString &value) {
		return QStringLiteral("%") + QString::number(value.size()) + QStringLiteral("%") + value;
	};
	const QString scriptOptions = QStringLiteral("streamsave-dump_mode=continuous,streamsave-autostart=yes,streamsave-output_label=overwrite,streamsave-save_directory=")
		+ mpvSubOption(target.absolutePath())
		+ QStringLiteral(",streamsave-force_title=") + mpvSubOption(streamTitle)
		+ QStringLiteral(",streamsave-force_extension=") + mpvSubOption("." + target.suffix());
	QStringList args;
	args << "--ytdl=yes" << "--script=" + scriptPath
		 << "--script-opts=" + scriptOptions
		 << "--cache=yes" << "--cache-pause=yes" << "--cache-pause-initial=yes" << "--cache-pause-wait=3"
		 << "--demuxer-max-bytes=1GiB" << "--demuxer-max-back-bytes=1GiB";
	const QString customInput = m_settings->value("Viewer/mpvInput").toString().trimmed();
	if (!customInput.isEmpty()) args << "--input-conf=" + customInput;
	args << "--" << url;
	if (!QProcess::startDetached(mpvPath, args)) {
		QMessageBox::warning(this, tr("mpv"), tr("Could not start mpv. Check the configured executable path."));
	}
}

void VideoPlayer::unload()
{
	m_mediaPlayer->stop();
	m_mediaPlayer->setSource(QUrl());
}

int VideoPlayer::duration()
{
	return m_mediaPlayer->duration();
}


void VideoPlayer::playPause()
{
	if (m_mediaPlayer->playbackState() == QMediaPlayer::PlayingState) {
		m_mediaPlayer->pause();
		ui->buttonPlayPause->setIcon(style()->standardIcon(QStyle::SP_MediaPlay));
	} else {
		m_mediaPlayer->play();
		ui->buttonPlayPause->setIcon(style()->standardIcon(QStyle::SP_MediaPause));
	}
}

#define SLIDER_DIVIDER 10
void VideoPlayer::durationChanged(qint64 duration)
{
	ui->sliderPosition->setMaximum(duration / SLIDER_DIVIDER);
	ui->sliderPosition->setSingleStep(duration / (SLIDER_DIVIDER * 100)); // 1 %
	ui->sliderPosition->setPageStep(duration / (SLIDER_DIVIDER * 10)); // 10 %
}

void VideoPlayer::positionChanged(qint64 pos)
{
	qint64 dur = m_mediaPlayer->duration();

	int position = (pos + 10) / 1000;
	int duration = dur / 1000;

	if (!ui->sliderPosition->isSliderDown()) {
		m_noSeek = true;
		ui->sliderPosition->setValue(pos / SLIDER_DIVIDER);
		m_noSeek = false;
	}

	const QTime currentTime((position / 3600) % 60, (position / 60) % 60, position % 60, pos % 1000);
	const QTime totalTime((duration / 3600) % 60, (duration / 60) % 60, duration % 60, dur % 1000);

	QString format = "mm:ss.zzz";
	if (duration > 60) {
		format = "mm:ss";
	}
	if (duration > 3600) {
		format = "hh:mm:ss";
	}

	QString tStr = currentTime.toString(format) + " / " + totalTime.toString(format);
	ui->labelDuration->setText(tStr);
}

void VideoPlayer::seek(int position)
{
	if (m_noSeek) {
		return;
	}

	m_mediaPlayer->setPosition(position * SLIDER_DIVIDER);
}
