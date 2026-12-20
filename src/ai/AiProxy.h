#pragma once

#include <inet/QtProxy.h>
#include <inet/webclient.h>

#ifdef APP_GUITAR
#include "ApplicationGlobal.h"
#include "platform.h"
#endif

namespace ai_proxy {

// NoProxy means an intentional direct connection. An empty optional is an
// invalid configuration and must never trigger a direct connection.
inline std::optional<QNetworkProxy> resolve(const QUrl &url)
{
	if (qt_proxy::bypass(url, qt_proxy::environment("NO_PROXY", "no_proxy"))) {
		return QNetworkProxy(QNetworkProxy::NoProxy);
	}
	const bool https = url.scheme() == "https";
	bool manual = false;
#ifdef APP_GUITAR
	const auto server = global ? platform::proxyServer(https, &manual) : qt_proxy::server_from_environment(https);
#else
	const auto server = qt_proxy::server_from_environment(https);
#endif
	if (server.isEmpty() && !manual) return QNetworkProxy(QNetworkProxy::NoProxy);
	return qt_proxy::parse(server);
}

inline bool configure(WebContext &context, const QUrl &url)
{
	const auto proxy = resolve(url);
	if (!proxy) return false;
	if (proxy->type() == QNetworkProxy::NoProxy) {
		context.set_proxy({});
		return true;
	}
	const bool socks = proxy->type() == QNetworkProxy::Socks5Proxy;
	if (!socks && proxy->type() != QNetworkProxy::HttpProxy) return false;
	QUrl server;
	server.setScheme(socks ? "socks5" : "http");
	server.setHost(proxy->hostName());
	server.setPort(proxy->port());
	if (!server.isValid() || server.host().isEmpty()) return false;
	context.set_proxy({server.toEncoded().toStdString(), proxy->user().toStdString(), proxy->password().toStdString()});
	return true;
}

} // namespace ai_proxy
