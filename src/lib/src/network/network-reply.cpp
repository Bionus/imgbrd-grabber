#include "network-reply.h"
#include <QMetaMethod>
#include <utility>
#include "custom-network-access-manager.h"
#include "functions.h"


static constexpr int ChallengePrefixSize = 16384;


NetworkReply::NetworkReply(QNetworkRequest request, CustomNetworkAccessManager *manager, QObject *parent)
	: QObject(parent), m_request(std::move(request)), m_manager(manager)
{
	init();
}

NetworkReply::NetworkReply(QNetworkRequest request, QByteArray data, CustomNetworkAccessManager *manager, QObject *parent)
	: QObject(parent), m_request(std::move(request)), m_data(std::move(data)), m_manager(manager), m_post(true)
{
	init();
}

NetworkReply::~NetworkReply()
{
	abort();

	if (m_reply != nullptr) {
		m_reply->deleteLater();
		m_reply = nullptr;
	}
}


void NetworkReply::init()
{
	timer.setSingleShot(true);
	connect(&timer, &QTimer::timeout, this, &NetworkReply::startNow);
}


QUrl NetworkReply::url() const
{
	if (m_reply != nullptr) {
		return m_reply->url();
	}
	return m_request.url();
}

QVariant NetworkReply::attribute(QNetworkRequest::Attribute code) const
{
	if (m_reply != nullptr) {
		return m_reply->attribute(code);
	}
	return QVariant();
}

QByteArray NetworkReply::readAll()
{
	if (m_reply != nullptr) {
		m_response = Response::Content;
		return m_reply->readAll();
	}
	return {};
}

qint64 NetworkReply::bytesAvailable() const
{
	if (m_reply != nullptr) {
		return m_reply->bytesAvailable();
	}
	return 0;
}

QNetworkReply::NetworkError NetworkReply::error() const
{
	if (m_reply != nullptr) {
		return m_reply->error();
	}
	if (m_aborted) {
		return QNetworkReply::NetworkError::OperationCanceledError;
	}
	if (m_challenge == Challenge::Failed) {
		return QNetworkReply::ContentAccessDenied;
	}
	return QNetworkReply::NetworkError::NoError;
}

QString NetworkReply::errorString() const
{
	if (m_challenge == Challenge::Failed) {
		return tr("Website verification required.");
	}
	if (m_reply != nullptr) {
		return m_reply->errorString();
	}
	return QString();
}

QNetworkReply *NetworkReply::networkReply() const
{
	return m_reply;
}

QByteArray NetworkReply::rawHeader(const QByteArray &headerName) const
{
	if (m_reply != nullptr) {
		return m_reply->rawHeader(headerName);
	}
	return {};
}


bool NetworkReply::isRunning() const
{
	// A reply that hasn't been actually started or aborted yet is considered as running
	if ((!m_started || timer.isActive() || m_challenge == Challenge::Waiting) && !m_aborted) {
		return true;
	}

	return m_reply != nullptr && m_reply->isRunning();
}


void NetworkReply::start(int msDelay)
{
	if (m_started) {
		return;
	}
	if (m_aborted) {
		m_aborted = false;
		return;
	}
	m_started = true;

	timer.setInterval(msDelay);
	timer.start();
}

bool NetworkReply::startedBefore(const QElapsedTimer &time) const
{
	return m_startedAt.isValid() && m_startedAt < time;
}

void NetworkReply::startNow()
{
	m_startedAt.start();
	m_response = Response::Unchecked;
	m_pendingReceived = -1;
	if (m_post) {
		m_reply = m_manager->post(m_request, m_data);
	} else {
		m_reply = m_manager->get(m_request);
	}

	connect(m_reply, &QNetworkReply::readyRead, this, [this]() {
		if (canDeliver()) {
			emit readyRead();
		}
	});
	connect(m_reply, &QNetworkReply::downloadProgress, this, [this](qint64 received, qint64 total) {
		if (canDeliver()) {
			m_pendingReceived = -1;
			emit downloadProgress(received, total);
		} else {
			m_pendingReceived = received;
			m_pendingTotal = total;
		}
	});
	connect(m_reply, &QNetworkReply::redirected, this, &NetworkReply::redirected);
	connect(m_reply, &QNetworkReply::finished, this, &NetworkReply::onFinished);

	m_reply->setParent(this);
}

bool NetworkReply::canDeliver(bool complete)
{
	// Classify a watched response once, before either its bytes or its size
	// reach the downloader. Short responses are classified when complete.
	if (m_response == Response::Unchecked) {
		if (!isSignalConnected(QMetaMethod::fromSignal(&NetworkReply::challengeDetected))) {
			m_response = Response::Content;
		} else if (complete || m_reply->bytesAvailable() >= ChallengePrefixSize) {
			m_response = isChallenge() ? Response::Verification : Response::Content;
		}
	}
	return m_response == Response::Content;
}

bool NetworkReply::isChallenge() const
{
	if (rawHeader("cf-mitigated").trimmed().compare("challenge", Qt::CaseInsensitive) == 0) {
		return true;
	}

	// A proxied 403 alone can be an ordinary denial. Look for actual challenge markup.
	return m_reply->bytesAvailable() > 0 && isChallengePage(m_reply->peek(ChallengePrefixSize));
}

void NetworkReply::onFinished()
{
	if (!m_aborted && !canDeliver(true)) {
		// Keep verification HTML out of parsers, downloads and rate-limit retries.
		m_reply->deleteLater();
		m_reply = nullptr;
		if (m_challenge == Challenge::None) {
			m_challenge = Challenge::Waiting;
			emit verificationPending();
			emit challengeDetected(this);
			return;
		}
		m_challenge = Challenge::Failed;
	} else if (!m_aborted && m_pendingReceived >= 0) {
		emit downloadProgress(m_pendingReceived, m_pendingTotal);
	}
	emit finished();
}

void NetworkReply::resolveChallenge(bool verified)
{
	if (m_challenge != Challenge::Waiting || m_aborted) {
		return;
	}
	if (!verified) {
		m_challenge = Challenge::Failed;
		emit finished();
		return;
	}

	m_challenge = Challenge::Retried;
	m_started = false;
	emit retryRequested();
}

void NetworkReply::abort()
{
	// Do nothing if we are already aborted or finished.
	if (m_aborted || m_challenge == Challenge::Failed || (m_reply != nullptr && !m_reply->isRunning())) {
		return;
	}

	m_aborted = true;
	if (m_reply != nullptr) {
		m_reply->abort();
	} else {
		emit finished();
	}
	if (timer.isActive()) {
		timer.stop();
	}
}
