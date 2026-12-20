#include "network-manager.h"
#include <utility>
#include "custom-network-access-manager.h"
#include "network-reply.h"


NetworkManager::NetworkManager(QObject *parent)
	: QObject(parent)
{
	m_manager = new CustomNetworkAccessManager(this);
}


int NetworkManager::maxConcurrency() const
{
	return m_maxConcurrency;
}

int NetworkManager::activeQueries() const
{
	return m_activeQueries;
}

void NetworkManager::setMaxConcurrency(int maxConcurrency)
{
	m_maxConcurrency = maxConcurrency;
}

int NetworkManager::interval(int key) const
{
	return m_throttlingManager.interval(key);
}

void NetworkManager::setInterval(int key, int msInterval)
{
	m_throttlingManager.setInterval(key, msInterval);
}


void NetworkManager::setCache(QAbstractNetworkCache *cache)
{
	return m_manager->setCache(cache);
}

QNetworkCookieJar *NetworkManager::cookieJar() const
{
	return m_manager->cookieJar();
}

void NetworkManager::setCookieJar(QNetworkCookieJar *cookieJar)
{
	return m_manager->setCookieJar(cookieJar);
}

void NetworkManager::setIgnoreSslErrors(bool ignore)
{
	m_manager->setIgnoreSslErrors(ignore);
}


NetworkReply *NetworkManager::get(QNetworkRequest request, int type)
{
	auto *reply = new NetworkReply(std::move(request), m_manager, this);
	append(reply, type);

	return reply;
}

NetworkReply *NetworkManager::post(QNetworkRequest request, QByteArray data, int type)
{
	auto *reply = new NetworkReply(std::move(request), std::move(data), m_manager, this);
	append(reply, type);

	return reply;
}

void NetworkManager::append(NetworkReply *reply, int type)
{
	m_queue.append({ type, reply });

	int activeQueries = m_activeQueries.fetchAndStoreRelaxed(m_maxConcurrency);
	for (int i = activeQueries; i < m_maxConcurrency; ++i) {
		QTimer::singleShot(0, this, SLOT(next()));
	}
}

void NetworkManager::clear()
{
	m_queue.clear();
}


void NetworkManager::next()
{
	if (m_queue.isEmpty()) {
		m_activeQueries.fetchAndAddRelaxed(-1);
		return;
	}

	auto pair = m_queue.dequeue();
	int type = pair.first;
	QPointer<NetworkReply> reply = pair.second;

	if (!reply.isNull() && reply->isRunning()) {
		const auto finished = connect(reply, &NetworkReply::finished, this, &NetworkManager::next);
		// Waiting for the user must not occupy a transfer slot. A retry rejoins
		// the queue and gets its own completion connection when it starts.
		connect(reply, &NetworkReply::verificationPending, this, [this, finished]() {
			disconnect(finished);
			next();
		}, Qt::SingleShotConnection);
		connect(reply, &NetworkReply::retryRequested, this, [this, type, reply]() {
			append(reply, type);
		}, Qt::SingleShotConnection);
		m_throttlingManager.start(type, reply);
	} else {
		next();
	}
}
