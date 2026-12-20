#pragma once

#include <QHostAddress>
#include <QNetworkProxy>
#include <QStringView>
#include <QUrl>
#include <algorithm>
#include <optional>

namespace qt_proxy {

inline QString environment(const char *upper, const char *lower)
{
	auto value = qEnvironmentVariable(upper);
	return value.isEmpty() ? qEnvironmentVariable(lower) : value;
}

inline QString server_from_environment(bool https)
{
	return https ? environment("HTTPS_PROXY", "https_proxy") : environment("HTTP_PROXY", "http_proxy");
}

inline bool bypass(const QUrl &url, const QString &no_proxy)
{
	const auto host = url.host();
	const QHostAddress address(host);
	if (host.compare("localhost", Qt::CaseInsensitive) == 0 || address.isLoopback()) return true;

	const int destination_port = url.port(url.scheme() == "https" ? 443 : 80);
	for (auto entry : no_proxy.split(',')) {
		entry = entry.trimmed();
		if (entry.contains('/')) {
			const auto subnet = QHostAddress::parseSubnet(entry);
			if (subnet.second >= 0 && !address.isNull() && address.isInSubnet(subnet)) return true;
			continue;
		}

		qsizetype port_separator = -1;
		QString entry_host = entry;
		if (entry.startsWith('[')) {
			const auto close = entry.indexOf(']');
			if (close < 0) continue;
			entry_host = entry.mid(1, close - 1);
			if (close + 1 < entry.size()) {
				if (entry[close + 1] != ':') continue;
				port_separator = close + 1;
			}
			if (QHostAddress(entry_host).protocol() != QAbstractSocket::IPv6Protocol) continue;
		} else if (entry.count(':') == 1) {
			port_separator = entry.indexOf(':');
			entry_host = entry.left(port_separator);
		}
		if (port_separator >= 0) {
			const auto port_text = QStringView(entry).sliced(port_separator + 1);
			bool valid = false;
			const int port = port_text.toInt(&valid);
			if (!valid || port < 1 || port > 65535 || port != destination_port) continue;
		}

		if (entry_host == "*") return true;
		const QHostAddress entry_address(entry_host);
		if (!address.isNull() || !entry_address.isNull()) {
			if (!address.isNull() && address == entry_address && address.scopeId() == entry_address.scopeId()) return true;
			continue;
		}
		if (entry_host.startsWith('.')) entry_host.remove(0, 1);
		if (!entry_host.isEmpty() && (host.compare(entry_host, Qt::CaseInsensitive) == 0 ||
				host.endsWith('.' + entry_host, Qt::CaseInsensitive))) return true;
	}
	return false;
}

inline std::optional<QNetworkProxy> parse(QString server)
{
	if (!server.contains("://")) server.prepend("http://");
	const auto start = server.indexOf("://") + 3;
	const auto authority = QStringView(server).sliced(start);
	const auto end = std::find_if(authority.begin(), authority.end(), [](QChar c) { return c == '/' || c == '?' || c == '#'; });
	if (end != authority.begin() && *(end - 1) == ':') return {};

	const QUrl url(server, QUrl::StrictMode);
	const bool socks = url.scheme() == "socks5";
	const int port = url.port(socks ? 1080 : 8080);
	if (url.hasQuery() || url.hasFragment() || (!url.path().isEmpty() && url.path() != "/")) return {};
	if (socks) {
		if (url.userName().isEmpty() != url.password().isEmpty() ||
		        url.userName().toUtf8().size() > 255 || url.password().toUtf8().size() > 255) return {};
	} else if (url.userName().contains(':') || (url.userName().isEmpty() && !url.password().isEmpty())) return {};
	if (!url.isValid() || url.host().isEmpty() || port < 1 || port > 65535 || (!socks && url.scheme() != "http")) return {};
	return QNetworkProxy(socks ? QNetworkProxy::Socks5Proxy : QNetworkProxy::HttpProxy,
	                     url.host(), port, url.userName(), url.password());
}

} // namespace qt_proxy
