#include "login/oauth2-login.h"
#include <QByteArray>
#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDesktopServices>
#include <QDir>
#include <QJsonDocument>
#include <QJsonObject>
#include <QOAuth2AuthorizationCodeFlow>
#include <QOAuthHttpServerReplyHandler>
#include <QRandomGenerator>
#include <QUrlQuery>
#include <limits>
#include <utility>
#include "auth/oauth2-auth.h"
#include "logger.h"
#include "login/site-network-access-manager.h"
#include "mixed-settings.h"
#include "models/profile.h"
#include "models/site.h"
#include "network/network-manager.h"
#include "network/network-reply.h"
#ifdef Q_OS_WIN
	#include "windows-url-protocol.h"
#endif


OAuth2Login::OAuth2Login(OAuth2Auth *auth, Site *site, NetworkManager *manager, MixedSettings *settings)
	: m_auth(auth), m_site(site), m_manager(manager), m_settings(settings)
{
	m_accessToken = m_settings->value("auth/accessToken").toString();
	m_refreshToken = m_settings->value("auth/refreshToken").toString();
	m_accessTokenExpiration = m_settings->value("auth/accessTokenExpiration").toDateTime();
	m_refreshTokenExpiration = m_settings->value("auth/refreshTokenExpiration").toDateTime();

	m_refreshTimer.setSingleShot(true);
	connect(&m_refreshTimer, &QTimer::timeout, this, &OAuth2Login::basicRefresh);
	// A site can outlive its entry in the profile.
	connect(m_site->getProfile(), &Profile::siteDeleted, this, [this](Site *site) {
		if (site == m_site) {
			m_refreshTimer.stop();
		}
	});
	connect(m_site->getProfile(), &QObject::destroyed, &m_refreshTimer, &QTimer::stop);

	// Saving site settings replaces the login object without logging in again.
	if (m_manager != nullptr && m_site->isLoggedIn()) {
		scheduleRefresh();
	}
}

bool OAuth2Login::isTestable() const
{
	return !m_auth->tokenUrl().isEmpty()
		&& ((m_auth->authType() != "authorization_code" && m_auth->authType() != "pkce") || !m_auth->authorizationUrl().isEmpty());
}

static QString generateCodeVerifier()
{
	quint32 bytes[16];
	QRandomGenerator::system()->fillRange(bytes);
	return QByteArray(reinterpret_cast<const char*>(bytes), sizeof(bytes)).toBase64(QByteArray::Base64UrlEncoding | QByteArray::OmitTrailingEquals);
}

static QString codeChallenge(const QString &verifier)
{
	return QCryptographicHash::hash(verifier.toLatin1(), QCryptographicHash::Sha256).toBase64(QByteArray::Base64UrlEncoding | QByteArray::OmitTrailingEquals);
}

QUrl OAuth2Login::startPixivLogin()
{
	// The browser dialog must not refresh the previously saved account.
	m_refreshTimer.stop();
	m_codeVerifier = generateCodeVerifier();
	QUrl url(m_auth->authorizationUrl());
	QUrlQuery query;
	query.addQueryItem("code_challenge", codeChallenge(m_codeVerifier));
	query.addQueryItem("code_challenge_method", "S256");
	query.addQueryItem("client", "pixiv-android");
	url.setQuery(query);
	return url;
}

void OAuth2Login::finishPixivLogin(const QUrl &origin, const QUrl &callback)
{
	// Pixiv returns the code through its app scheme, but expects the HTTPS redirect URI at exchange.
	const QString verifier = std::exchange(m_codeVerifier, QString());
	const QUrlQuery query(callback);
	const QStringList codes = query.allQueryItemValues("code", QUrl::FullyDecoded);
	if (verifier.isEmpty() || origin.scheme() != "https" || !origin.host().endsWith(".pixiv.net")
		|| callback.adjusted(QUrl::RemoveQuery) != QUrl("pixiv://account/login")
		|| query.hasQueryItem("error") || codes.size() != 1 || codes.first().isEmpty()) {
		emit loggedIn(Result::Failure);
		return;
	}

	postRequest({
		{ "grant_type", "authorization_code" },
		{ "code", codes.first() },
		{ "code_verifier", verifier },
		{ "redirect_uri", m_auth->redirectUrl() },
		{ "include_policy", "true" }
	});
}

// https://www.oauth.com/oauth2-servers/access-tokens/client-credentials/
void OAuth2Login::loginClientCredentials()
{
	QList<QStrP> body;
	body << QStrP("grant_type", "client_credentials");

	postRequest(body);
}

// https://www.oauth.com/oauth2-servers/access-tokens/password-grant/
void OAuth2Login::loginPassword()
{
	const QString pseudo = m_settings->value("auth/pseudo").toString();
	const QString password = m_settings->value("auth/password").toString();

	// Fix for Pixiv (issue #1765)
	// TODO(Bionus): do this correctly in the JS file
	QMap<QString, QByteArray> headers;
	QString time = QDateTime::currentDateTimeUtc().toString(Qt::ISODate);
	QString hash = time + "28c1fdd170a5204386cb1313c7077b34f83e4aaf4aa829ce78c231e05b0bae2c";
	headers.insert("X-Client-Time", time.toLatin1());
	headers.insert("X-Client-Hash", QCryptographicHash::hash(hash.toLatin1(), QCryptographicHash::Md5).toHex());

	QList<QStrP> body;
	body << QStrP("grant_type", "password");
	body << QStrP("username", pseudo);
	body << QStrP("password", password);

	postRequest(body, headers);
}

// Similar to "password" but using a JSON body instead
void OAuth2Login::loginPasswordJson()
{
	QNetworkRequest request(m_site->fixUrl(m_auth->tokenUrl()));

	// Build headers
	m_site->setRequestHeaders(request);
	request.setHeader(QNetworkRequest::ContentTypeHeader, "application/json");

	// Build body
	QJsonObject bodyJson;
	bodyJson["login"] = m_settings->value("auth/pseudo").toString();
	bodyJson["password"] = m_settings->value("auth/password").toString();
	QJsonDocument jsonDoc(bodyJson);
	const QByteArray data = jsonDoc.toJson();

	// Post request and wait for a reply
	m_tokenReply = m_manager->post(request, data);
	connect(m_tokenReply, &NetworkReply::finished, this, &OAuth2Login::loginFinished);
}

void OAuth2Login::postRequest(QList<QStrP> body, QMap<QString, QByteArray> headers)
{
	QNetworkRequest request(m_site->fixUrl(m_auth->tokenUrl()));

	// Client authentication
	const QString consumerKey = m_settings->value("auth/consumerKey").toString();
	const QString consumerSecret = m_settings->value("auth/consumerSecret").toString();
	if (!consumerKey.isEmpty() && !consumerSecret.isEmpty()) {
		const QString clientAuthentication = m_auth->clientAuthentication();
		if (clientAuthentication == "header") {
			const QByteArray bearerCredentials = QUrl::toPercentEncoding(consumerKey) + ":" + QUrl::toPercentEncoding(consumerSecret);
			const QByteArray base64BearerCredentials = bearerCredentials.toBase64();
			headers.insert("Authorization", "Basic " + base64BearerCredentials);
		} else {
			body << QStrP("client_id", consumerKey);
			body << QStrP("client_secret", consumerSecret);
		}
	}

	// Scopes
	const QStringList scopes = m_auth->scopes();
	if (!scopes.isEmpty()) {
		body << QStrP("scope", scopes.join(' '));
	}

	// Build headers
	m_site->setRequestHeaders(request);
	for (auto it = headers.constBegin(); it != headers.constEnd(); ++it) {
		request.setRawHeader(it.key().toLatin1(), it.value());
	}

	// Build body
	QString bodyStr;
	for (const QStrP &pair : body) {
		bodyStr += (!bodyStr.isEmpty() ? "&" : "") + pair.first + "=" + QUrl::toPercentEncoding(pair.second);
	}
	const QByteArray data = bodyStr.toUtf8();
	request.setHeader(QNetworkRequest::ContentTypeHeader, "application/x-www-form-urlencoded;charset=UTF-8");

	// Post request and wait for a reply
	m_tokenReply = m_manager->post(request, data);
	connect(m_tokenReply, &NetworkReply::finished, this, &OAuth2Login::loginFinished);
}

// https://www.oauth.com/oauth2-servers/access-tokens/authorization-code-request/
void OAuth2Login::loginAuthorizationCode()
{
	const QString consumerKey = m_settings->value("auth/consumerKey").toString();
	const QString consumerSecret = m_settings->value("auth/consumerSecret").toString();

	if (consumerKey.isEmpty()) {
		log(QStringLiteral("[%1] You need a client ID to go through the OAuth authorization code flow").arg(m_site->url()), Logger::Warning);
		emit loggedIn(Result::Failure);
		return;
	}

	const QString urlProtocol = m_auth->urlProtocol();
	if (!urlProtocol.isEmpty()) {
		#ifdef Q_OS_WIN
			if (protocolExists(urlProtocol)) {
				protocolUninstall(urlProtocol);
			}
			protocolInstall(urlProtocol, QStringLiteral(R"("%1" --url-protocol "%2")").arg(QDir::toNativeSeparators(qApp->applicationFilePath()), "%1"));
		#else
			log(QStringLiteral("[%1] This OAuth 2 login requires a custom URL protocol, which is only supported on Windows").arg(m_site->url()), Logger::Error);
		#endif
	}

	auto *manager = new SiteNetworkAccessManager(m_site, this);
	auto *flow = new QOAuth2AuthorizationCodeFlow(manager, this);
	flow->setClientIdentifier(consumerKey);
	flow->setClientIdentifierSharedKey(consumerSecret);
	flow->setAuthorizationUrl(m_site->fixUrl(m_auth->authorizationUrl()));
	flow->setAccessTokenUrl(m_site->fixUrl(m_auth->tokenUrl()));

	const QStringList scopes = m_auth->scopes();
	if (!scopes.isEmpty()) {
		flow->setScope(scopes.join(' '));
	}

	auto *replyHandler = new QOAuthHttpServerReplyHandler(58923, this);
	flow->setReplyHandler(replyHandler);

	// Ensure the response handler HTTP server could be started properly
	if (!replyHandler->isListening()) {
		log(QStringLiteral("[%1] OAuth2 HTTP handler not started").arg(m_site->url()), Logger::Error);
		emit loggedIn(Result::Failure);

		flow->deleteLater();
		manager->deleteLater();
		replyHandler->deleteLater();
		return;
	}
	log(QStringLiteral("[%1] OAuth2 HTTP handler listening on port %2").arg(m_site->url(), QString::number(replyHandler->port())), Logger::Info);

	// Detect when the connection succeeded
	QObject::connect(flow, &QOAuth2AuthorizationCodeFlow::statusChanged, [=](QAbstractOAuth::Status status) {
		if (status == QAbstractOAuth::Status::Granted) {
			#ifdef Q_OS_WIN
				if (!urlProtocol.isEmpty()) {
					protocolUninstall(urlProtocol);
				}
			#endif

			m_accessToken = flow->token();
			m_refreshToken = flow->refreshToken();
			m_accessTokenExpiration = flow->expirationAt();
			m_refreshTokenExpiration = QDateTime();
			m_settings->setValue("auth/accessToken", m_accessToken);
			m_settings->setValue("auth/refreshToken", m_refreshToken);
			m_settings->setValue("auth/accessTokenExpiration", m_accessTokenExpiration);
			m_settings->remove("auth/refreshTokenExpiration");
			scheduleRefresh();

			emit loggedIn(Result::Success);

			flow->deleteLater();
			manager->deleteLater();
			replyHandler->deleteLater();
		}
	});

	// PKCE challenge
	if (m_auth->authType() == "pkce") {
		const QString codeVerifier = generateCodeVerifier();
		flow->setModifyParametersFunction([=](QAbstractOAuth::Stage stage, QMultiMap<QString, QVariant> *parameters) {
			if (stage == QAbstractOAuth::Stage::RequestingAuthorization) {
				parameters->insert("code_challenge", codeChallenge(codeVerifier));
				parameters->insert("code_challenge_method", "S256");

				// TODO(Bionus): do this correctly in the JS file
				parameters->insert("client", "pixiv-android");
			}
			if (stage == QAbstractOAuth::Stage::RequestingAccessToken) {
				parameters->insert("code_verifier", codeVerifier);
				parameters->insert("include_policy", true);

				const QString redirectUrl = m_auth->redirectUrl();
				if (!redirectUrl.isEmpty()) {
					parameters->insert("redirect_uri", m_site->fixUrl(redirectUrl).toString(QUrl::FullyEncoded));
				}
			}
		});
	}

	// Open browser when necessary
	connect(flow, &QOAuth2AuthorizationCodeFlow::authorizeWithBrowser, [=](const QUrl &url) {
		log(QStringLiteral("[%1] Login with OAuth2 via browser `%2`").arg(m_site->url(), url.toString()), Logger::Info);

		// Override OAuth 2 "state" security for sites that don't support it
		disconnect(replyHandler, &QAbstractOAuthReplyHandler::callbackReceived, flow, &QOAuth2AuthorizationCodeFlow::authorizationCallbackReceived);
		connect(replyHandler, &QAbstractOAuthReplyHandler::callbackReceived, [=](QVariantMap values) {
			values.insert("state", QUrlQuery(url).queryItemValue("state"));
			flow->authorizationCallbackReceived(values);
		});

		QDesktopServices::openUrl(url);
	});

	flow->grant();
}

void OAuth2Login::login()
{
	// If the current access token is invalid, but we have a valid refresh token, perform a refresh instead of a login flow
	const QDateTime now = QDateTime::currentDateTimeUtc();
	if (hasValidRefreshToken(now) && (!m_accessTokenExpiration.isValid() || m_accessTokenExpiration <= now)) {
		refresh(true);
		return;
	}

	// If we still have a valid access token, we can skip the login flow
	if (!m_accessToken.isEmpty() && m_accessTokenExpiration > now) {
		scheduleRefresh();
		emit loggedIn(Result::Success);
		return;
	}

	const QString type = m_auth->authType();
	if (type == "client_credentials") {
		loginClientCredentials();
	} else if (type == "password") {
		loginPassword();
	} else if (type == "password_json") {
		loginPasswordJson();
	} else if (type == "refresh_token") {
		refresh(true);
	} else if (type == "authorization_code" || type == "pkce") {
		loginAuthorizationCode();
	}
}

void OAuth2Login::loginFinished()
{
	const auto result = readResponse(m_tokenReply) ? Result::Success : Result::Failure;
	emit loggedIn(result);
}

bool OAuth2Login::hasValidRefreshToken(const QDateTime &now) const
{
	return !m_refreshToken.isEmpty() && (!m_refreshTokenExpiration.isValid() || m_refreshTokenExpiration > now);
}

void OAuth2Login::scheduleRefresh()
{
	m_refreshTimer.stop();
	const QDateTime now = QDateTime::currentDateTimeUtc();
	const qint64 delay = now.msecsTo(m_accessTokenExpiration) / 2;
	if (m_accessToken.isEmpty() || delay <= 0 || !hasValidRefreshToken(now)) {
		return;
	}

	// Refresh halfway through the remaining lifetime, within QTimer's interval range.
	m_refreshTimer.start(static_cast<int>(qMin<qint64>(delay, std::numeric_limits<int>::max())));
}

void OAuth2Login::basicRefresh()
{
	if (hasValidRefreshToken(QDateTime::currentDateTimeUtc())) {
		refresh(false);
	}
}

void OAuth2Login::refresh(bool login)
{
	// Don't try to refresh while a refresh is already in progress
	if (m_refreshing) {
		if (login) {
			m_refreshForLogin = true;
		}
		return;
	}

	log(QStringLiteral("[%1] Refreshing OAuth2 token...").arg(m_site->url()), Logger::Info);

	// Without a refresh token, there's nothing to do
	if (!hasValidRefreshToken(QDateTime::currentDateTimeUtc())) {
		log(QStringLiteral("[%1] Cannot refresh OAuth2 token without a valid refresh token").arg(m_site->url()), Logger::Warning);
		if (login) {
			emit loggedIn(Result::Failure);
		}
		m_refreshing = false;
		return;
	}

	// Set the refresh status and block other refresh requests until this one is completed
	m_refreshTimer.stop();
	m_refreshing = true;
	m_refreshForLogin = login;

	QNetworkRequest request(m_site->fixUrl(m_auth->tokenUrl()));
	m_site->setRequestHeaders(request);

	// Build body
	QByteArray data;
	if (m_auth->authType() == "password_json") {
		QJsonObject bodyJson;
		bodyJson["refresh_token"] = m_refreshToken;
		QJsonDocument jsonDoc(bodyJson);

		data = jsonDoc.toJson();
		request.setHeader(QNetworkRequest::ContentTypeHeader, "application/json");
	} else {
		const QString consumerKey = m_settings->value("auth/consumerKey").toString();
		const QString consumerSecret = m_settings->value("auth/consumerSecret").toString();
		QList<QStrP> body {
			{ "grant_type", "refresh_token" },
			{ "client_id", consumerKey },
			{ "client_secret", consumerSecret },
			{ "refresh_token", m_refreshToken }
		};
		if (m_site->type() == "Pixiv") {
			body << QStrP("include_policy", "true");
		}

		QString bodyStr;
		for (const QStrP &pair : body) {
			bodyStr += (!bodyStr.isEmpty() ? "&" : "") + pair.first + "=" + QUrl::toPercentEncoding(pair.second);
		}

		data = bodyStr.toUtf8();
		request.setHeader(QNetworkRequest::ContentTypeHeader, "application/x-www-form-urlencoded;charset=UTF-8");
	}

	// Post request and wait for a reply
	m_refreshReply = m_manager->post(request, data);
	connect(m_refreshReply, &NetworkReply::finished, this, &OAuth2Login::refreshFinished);
}

void OAuth2Login::refreshFinished()
{
	const bool ok = readResponse(m_refreshReply);
	m_refreshing = false;

	// If we're not doing a refresh triggered by a login flow, we can stop here and not emit anything
	if (!m_refreshForLogin) {
		return;
	}

	if (!ok) {
		if (m_auth->authType() == "refresh_token") {
			log(QStringLiteral("[%1] Refresh failed").arg(m_site->url()), Logger::Warning);
			emit loggedIn(Result::Failure);
			return;
		}

		log(QStringLiteral("[%1] Refresh failed, clearing tokens and re-trying login...").arg(m_site->url()), Logger::Warning);
		m_accessToken.clear();
		m_settings->remove("auth/accessToken");
		m_refreshToken.clear();
		m_settings->remove("auth/refreshToken");
		m_accessTokenExpiration = QDateTime();
		m_settings->remove("auth/accessTokenExpiration");
		m_refreshTokenExpiration = QDateTime();
		m_settings->remove("auth/refreshTokenExpiration");
		login();
	} else {
		emit loggedIn(Result::Success);
	}
}

/**
 * Extract the "exp" claim from a JSON Web Token.
 * @param jwt The JWT to parse.
 * @return The "exp" claim from the token, parsed as a datetime on success. A null datetime on error.
 */
QDateTime extractJwtExpiration(const QString &jwt)
{
	// Ignore strings that do not look like a JWT
	if (jwt.count('.') != 2) {
		return {};
	}

	// Parse the JWT payload as JSON
	const QStringList parts = jwt.split('.');
	const QJsonDocument jsonPayloadDoc = QJsonDocument::fromJson(QByteArray::fromBase64(parts[1].toUtf8()));
	if (jsonPayloadDoc.isNull()) {
		return {};
	}

	// Extract the "exp" claim from the payload
	const QJsonObject jsonPayload = jsonPayloadDoc.object();
	const QJsonValue jsonExp = jsonPayload.value("exp");
	if (!jsonExp.isUndefined()) {
		QDateTime exp = QDateTime::fromSecsSinceEpoch(jsonExp.toInt(), Qt::UTC);
		if (exp.isValid()) {
			return exp;
		}
	}

	return {};
}

bool OAuth2Login::readResponse(NetworkReply *reply)
{
	const QString result = reply->readAll();
	QJsonParseError parseError;
	const QJsonDocument jsonDocument = QJsonDocument::fromJson(result.toUtf8(), &parseError);

	// Ensure we got a proper JSON
	if (jsonDocument.isNull()) {
		log(QStringLiteral("[%1] Error parsing OAuth2 JSON response: %2 at position %3").arg(m_site->url(), parseError.errorString()).arg(parseError.offset), Logger::Warning);
		return false;
	}

	// Some OAuth2 API wrap their responses in 'response' JSON objects
	QJsonObject jsonObject = jsonDocument.object();
	if (!jsonObject.contains("token_type") && jsonObject.contains("response")) {
		jsonObject = jsonObject.value("response").toObject();
	}

	const QJsonValue tokenType = jsonObject.value("token_type");
	if (tokenType.isUndefined()) {
		const QJsonValue error = jsonObject.value("error");
		if (!error.isUndefined()) {
			log(QStringLiteral("[%1] Error during OAuth2 login: %2").arg(m_site->url(), error.toString()), Logger::Warning);
		} else {
			log(QStringLiteral("[%1] No OAuth2 token type received").arg(m_site->url()), Logger::Warning);
		}
		return false;
	}
	if (tokenType.toString().toLower() != QLatin1String("bearer")) {
		log(QStringLiteral("[%1] Wrong OAuth2 token type received (%2).").arg(m_site->url(), tokenType.toString()), Logger::Warning);
		return false;
	}

	// Never replace valid credentials with a partial response from an interactive login.
	const QString accessToken = jsonObject.value("access_token").toString();
	if (reply->error() != QNetworkReply::NoError || accessToken.isEmpty()
		|| (reply == m_tokenReply && m_auth->urlProtocol() == "pixiv" && jsonObject.value("refresh_token").toString().isEmpty())) {
		return false;
	}
	m_accessToken = accessToken;
	m_settings->setValue("auth/accessToken", m_accessToken);
	log(QStringLiteral("[%1] Successfully received OAuth2 access token").arg(m_site->url()), Logger::Debug);

	if (jsonObject.contains("refresh_token")) {
		m_refreshToken = jsonObject.value("refresh_token").toString();
		m_refreshTokenExpiration = extractJwtExpiration(m_refreshToken);
		m_settings->setValue("auth/refreshToken", m_refreshToken);
		log(QStringLiteral("[%1] Successfully received OAuth2 refresh token").arg(m_site->url()), Logger::Debug);
	}

	bool expires = jsonObject.contains("expires");
	bool expires_in = jsonObject.contains("expires_in");
	if (expires || expires_in) {
		int expiresSecond = jsonObject.value(expires ? "expires" : "expires_in").toInt();
		m_accessTokenExpiration = QDateTime::currentDateTime().addSecs(expiresSecond);
	} else {
		m_accessTokenExpiration = extractJwtExpiration(m_accessToken);
	}

	if (!m_accessTokenExpiration.isNull()) {
		log(QStringLiteral("[%1] Token will expire at '%2'").arg(m_site->url(), m_accessTokenExpiration.toString("yyyy-MM-dd HH:mm:ss")), Logger::Debug);
		m_settings->setValue("auth/accessTokenExpiration", m_accessTokenExpiration);
	} else {
		m_settings->remove("auth/accessTokenExpiration");
	}

	if (!m_refreshTokenExpiration.isNull()) {
		m_settings->setValue("auth/refreshTokenExpiration", m_refreshTokenExpiration);
	} else {
		m_settings->remove("auth/refreshTokenExpiration");
	}

	scheduleRefresh();
	return true;
}

void OAuth2Login::complementRequest(QNetworkRequest *request) const
{
	// Trigger a token refresh in the background if the access token is expired and we have a valid refresh token
	const QDateTime now = QDateTime::currentDateTimeUtc();
	if (hasValidRefreshToken(now) && (!m_accessTokenExpiration.isValid() || m_accessTokenExpiration <= now)) {
		const_cast<OAuth2Login*>(this)->refresh(false);
	}

	if (!m_accessToken.isEmpty()) {
		request->setRawHeader("Authorization", "Bearer " + m_accessToken.toUtf8());
	}
}
