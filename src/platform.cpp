#include "platform.h"
#include "ApplicationGlobal.h"
#include <common/misc.h>
#include "inet/QtProxy.h"
#include "inet/webclient.h"
#include <mutex>

namespace platform {

namespace {
struct ProxySettings {
	QString type;
	QString server;
};

std::mutex proxy_settings_mutex;
ProxySettings proxy_settings;

QString configuredProxy(const ProxySettings &settings, bool https)
{
	if (settings.type == "manual") return settings.server;
	if (settings.type == "none") return {};
	auto proxy = qt_proxy::server_from_environment(https);
#ifdef Q_OS_WIN
	if (proxy.isEmpty() && settings.type == "auto") proxy = getWin32HttpProxy();
#endif
	return proxy;
}
} // namespace

QString proxyServer(bool https, bool *manual)
{
	ProxySettings settings;
	{
		const std::lock_guard lock(proxy_settings_mutex);
		settings = proxy_settings;
	}
	if (manual) *manual = settings.type == "manual";
	return configuredProxy(settings, https);
}

void updateAiProxySettings()
{
	const std::lock_guard lock(proxy_settings_mutex);
	proxy_settings = {global->appsettings.proxy_type, global->appsettings.proxy_server};
}

void initNetworking()
{
	updateAiProxySettings();
#ifndef USE_LIBCURL
	const auto &type = global->appsettings.proxy_type;
	const bool enabled = type == "auto" || type == "manual";
	global->webcx()->set_http_proxy(enabled ? misc::makeProxyServerURL(proxyServer(false).toStdString()) : std::string{});
	global->webcx()->set_https_proxy(enabled ? misc::makeProxyServerURL(proxyServer(true).toStdString()) : std::string{},
	                                type != "auto");
#endif
}

} // namespace platform

