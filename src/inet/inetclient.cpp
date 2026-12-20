#include <inet/inetclient.h>
#include <cstring>
#include <charconv>
#include <algorithm>

InetClient::URL::URL(const std::string &addr)
{
	data_.full_request = addr;

	// Initialize with defaults
	data_.scheme = "http";
	data_.host = "";
	data_.port = 0;
	data_.path = "/";

	if (addr.empty()) {
		return;
	}

	char const *str = addr.c_str();
	char const *left = str;
	char const *right = strstr(left, "://");

	// Parse scheme (http, https, etc.)
	if (right) {
		if (right > left) { // Ensure scheme isn't empty
			data_.scheme.assign(str, right - str);
			left = right + 3;
		} else {
			left = right + 3; // Skip "://" but use default scheme
		}
	}

	// Find start of path, or end of string if no path
	right = strpbrk(left, "/?#");
	if (!right) {
		right = left + strlen(left);
	}

	// Split the authority first so query colons and bracketed IPv6 are unambiguous.
	if (left == right) return;
	auto host_end = std::find(left, right, ':');
	auto separator = host_end;
	if (*left == '[') {
		host_end = std::find(++left, right, ']');
		if (host_end == right) return;
		separator = host_end + 1;
	}
	if (host_end == left) return;
	if (separator != right) {
		if (*separator != ':') return;
		unsigned port = 0;
		auto parsed = std::from_chars(separator + 1, right, port);
		if (parsed.ec != std::errc{} || parsed.ptr != right || port == 0 || port > 65535) return;
		data_.port = (int)port;
	}
	data_.host.assign(left, host_end);

	// Extract path
	if (*right == '?') {
		data_.path += right;
	} else if (*right == '/') {
		data_.path = right;
	}
}

bool InetClient::URL::is_ssl() const
{
	if (scheme() == "https") return true;
	if (scheme() == "http") return false;
	if (port() == 443) return true;
	return false;
}
