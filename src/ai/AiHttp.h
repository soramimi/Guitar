#pragma once

#include "AiTransport.h"
#include <QCoreApplication>
#include <QEventLoop>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QTimer>
#include <atomic>
#include <inet/QtProxy.h>
#include <inet/inetclient.h>
#include <memory>

#ifdef APP_GUITAR
#include "ApplicationGlobal.h"
#include "platform.h"
#endif

// Each request owns its Qt objects in the calling worker thread. TLS errors are
// fatal; redirects are not followed with credentials. Only metadata may be logged.
class AiHttp {
	Q_DECLARE_TR_FUNCTIONS(AiHttp)
public:
	using Error = GenerativeAI::TransportError;
private:
	std::shared_ptr<std::atomic_bool> cancelled_;
	QByteArray body_;
	int timeout_ms_;
	Error error_ = Error::None;
	QNetworkReply::NetworkError network_error_ = QNetworkReply::NoError;
	int fail(Error error)
	{
		error_ = error;
		body_.clear();
		return -1;
	}
	int perform(InetClient::Request const &request, InetClient::Post const *post)
	{
		body_.clear();
		error_ = Error::None;
		network_error_ = QNetworkReply::NoError;
		if (cancelled_ && cancelled_->load()) return fail(Error::Cancelled);
		if (!QCoreApplication::instance() || QCoreApplication::closingDown()) return fail(Error::NotInitialized);
		QUrl url(QString::fromStdString(request.url().full_request()), QUrl::StrictMode);
		if (!url.isValid() || url.host().isEmpty() || url.port(80) == 0 || (url.scheme() != "https" && url.scheme() != "http")) return fail(Error::InvalidUrl);
		QNetworkAccessManager manager;
		if (qt_proxy::bypass(url, qt_proxy::environment("NO_PROXY", "no_proxy"))) {
			manager.setProxy(QNetworkProxy::NoProxy);
		} else {
			const bool https = url.scheme() == "https";
#ifdef APP_GUITAR
			const auto server = global ? platform::proxyServer(https) : qt_proxy::server_from_environment(https);
#else
			const auto server = qt_proxy::server_from_environment(https);
#endif
			if (server.isEmpty()) {
				manager.setProxy(QNetworkProxy::NoProxy);
			} else {
				const auto proxy = qt_proxy::parse(server);
				if (!proxy) return fail(Error::InvalidProxy);
				manager.setProxy(*proxy);
			}
		}
		QNetworkRequest req(url);
		req.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::ManualRedirectPolicy);
		for (auto const &header : request.headers()) {
			auto pos = header.find(':');
			if (pos != std::string::npos) {
				req.setRawHeader(QByteArray::fromStdString(header.substr(0, pos)).trimmed(), QByteArray::fromStdString(header.substr(pos + 1)).trimmed());
			}
		}
		QNetworkReply *reply;
		if (post) {
			req.setHeader(QNetworkRequest::ContentTypeHeader, QString::fromStdString(post->content_type));
			reply = manager.post(req, QByteArray(post->data.data(), post->data.size()));
		} else {
			reply = manager.get(req);
		}
		reply->setReadBufferSize(65536);
		QEventLoop loop;
		auto abort = [&](Error reason) {
			if (error_ != Error::None) return;
			error_ = reason;
			reply->abort();
			loop.quit();
		};
		auto read = [&] {
			auto chunk = reply->readAll();
			if (body_.size() + chunk.size() > GenerativeAI::max_response_bytes) {
				abort(Error::ResponseTooLarge);
			} else {
				body_ += chunk;
			}
		};
		QObject::connect(reply, &QNetworkReply::readyRead, &loop, read);
		QObject::connect(reply, &QNetworkReply::finished, &loop, &QEventLoop::quit);
		QTimer deadline;
		deadline.setSingleShot(true);
		deadline.setTimerType(Qt::PreciseTimer);
		QObject::connect(&deadline, &QTimer::timeout, &loop, [&] { abort(Error::Timeout); });
		deadline.start(timeout_ms_);
		QTimer cancellation;
		QObject::connect(&cancellation, &QTimer::timeout, &loop, [&] {
			if (cancelled_ && cancelled_->load()) {
				abort(Error::Cancelled);
			}
		});
		cancellation.start(25);
		if (!reply->isFinished()) loop.exec();
		if (error_ == Error::None) read();
		if (error_ != Error::None) return fail(error_);
		int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
		if (status == 0 || (reply->error() != QNetworkReply::NoError && status < 400)) {
			network_error_ = reply->error();
			return fail(Error::Network);
		}
		return status;
	}
public:
	explicit AiHttp(std::shared_ptr<std::atomic_bool> cancelled = { }, int timeout_ms = GenerativeAI::default_timeout_seconds * 1000)
		: cancelled_(std::move(cancelled))
		, timeout_ms_(timeout_ms)
	{
	}
	Error error() const { return error_; }
	QNetworkReply::NetworkError network_error() const { return network_error_; }
	QString error_message() const
	{
		// Qt's raw error string can include the request URL and its credentials.
		switch (error_) {
		case Error::None: return {};
		case Error::InvalidUrl: return tr("Invalid AI endpoint URL.");
		case Error::InvalidProxy: return tr("Invalid proxy settings.");
		case Error::Cancelled: return tr("The request was cancelled.");
		case Error::Timeout: return tr("The request timed out after %1 s.").arg(timeout_ms_ / 1000.0);
		case Error::ResponseTooLarge: return tr("The response exceeded the 4 MiB limit.");
		case Error::NotInitialized: return tr("AI requests require a running QCoreApplication instance.");
		case Error::Network: break;
		}
		switch (network_error_) {
		case QNetworkReply::HostNotFoundError: return tr("Could not resolve the server name.");
		case QNetworkReply::ConnectionRefusedError: return tr("The server refused the connection.");
		case QNetworkReply::RemoteHostClosedError: return tr("The server closed the connection unexpectedly.");
		case QNetworkReply::SslHandshakeFailedError: return tr("TLS handshake failed. Check the server certificate.");
		case QNetworkReply::TimeoutError: return tr("The network connection timed out.");
		case QNetworkReply::ProxyAuthenticationRequiredError: return tr("Proxy authentication is required.");
		case QNetworkReply::ProxyNotFoundError:
		case QNetworkReply::ProxyConnectionRefusedError:
		case QNetworkReply::ProxyConnectionClosedError:
		case QNetworkReply::ProxyTimeoutError:
		case QNetworkReply::UnknownProxyError: return tr("Proxy connection failed (Qt error %1).").arg(network_error_);
		default: return tr("Network request failed (Qt error %1).").arg(network_error_);
		}
	}
	int get(InetClient::Request const &request)
	{
		return perform(request, nullptr);
	}
	int post(InetClient::Request const &request, InetClient::Post const *data)
	{
		return perform(request, data);
	}
	char const *content_data() const
	{
		return body_.constData();
	}
	size_t content_length() const
	{
		return static_cast<size_t>(body_.size());
	}
};
