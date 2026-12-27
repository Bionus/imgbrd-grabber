#ifndef NETWORK_REPLY_H
#define NETWORK_REPLY_H

#include <QByteArray>
#include <QElapsedTimer>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QObject>
#include <QTimer>


class CustomNetworkAccessManager;
class QUrl;
class QVariant;

class NetworkReply : public QObject
{
	Q_OBJECT

	public:
		typedef QNetworkReply::NetworkError NetworkError;

		NetworkReply(QNetworkRequest request, CustomNetworkAccessManager *manager, QObject *parent = nullptr);
		NetworkReply(QNetworkRequest request, QByteArray data, CustomNetworkAccessManager *manager, QObject *parent = nullptr);
		~NetworkReply() override;

		QUrl url() const;
		QVariant attribute(QNetworkRequest::Attribute code) const;
		QByteArray readAll();
		qint64 bytesAvailable() const;
		NetworkError error() const;
		QString errorString() const;
		QNetworkReply *networkReply() const;
		QByteArray rawHeader(const QByteArray &headerName) const;
		bool isRunning() const;
		bool startedBefore(const QElapsedTimer &time) const;
		void resolveChallenge(bool verified);

	public slots:
		void start(int msDelay = 0);
		void abort();

	protected slots:
		void init();
		void startNow();

	signals:
		void readyRead();
		void downloadProgress(qint64 bytesReceived, qint64 bytesTotal);
		void redirected(const QUrl &url);
		void verificationPending();
		void challengeDetected(NetworkReply *reply);
		void retryRequested();
		void finished();

	private:
		bool canDeliver(bool complete = false);
		bool isChallenge() const;
		void onFinished();

		QNetworkRequest m_request;
		QByteArray m_data;
		CustomNetworkAccessManager *m_manager;
		bool m_post = false;
		bool m_started = false;
		bool m_aborted = false;
		enum class Response { Unchecked, Content, Verification };
		Response m_response = Response::Unchecked;
		qint64 m_pendingReceived = -1;
		qint64 m_pendingTotal = -1;
		enum class Challenge { None, Waiting, Retried, Failed };
		Challenge m_challenge = Challenge::None;
		QNetworkReply *m_reply = nullptr;
		QTimer timer;
		QElapsedTimer m_startedAt;
};

#endif // NETWORK_REPLY_H
