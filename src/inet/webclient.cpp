
#ifndef _WIN32
#include <arpa/inet.h>
#endif
#include <inet/webclient.h>
#include <algorithm>
#include <chrono>
#include <charconv>
#include <cerrno>
#include <condition_variable>
#include <cstdlib>
#include <cstring>
#include <iterator>
#include <limits>
#include <mutex>
#include <thread>
#include <utility>

#ifdef _WIN32
#include <winsock2.h>
#include <windows.h>
#include <WS2tcpip.h>
#include <wincrypt.h>
#pragma comment(lib, "ws2_32.lib")
#pragma comment(lib, "crypt32.lib")
typedef SOCKET socket_t;
#pragma warning(disable:4996)
#else
#include <unistd.h>
#include <signal.h>
#include <pthread.h>
#include <poll.h>
#include <fcntl.h>
#include <sys/types.h>
#include <sys/socket.h>
#include <sys/ioctl.h>
#include <netinet/in.h>
#include <net/if.h>
#include <netdb.h>
#define closesocket(S) ::close(S)
using socket_t = int;
#define INVALID_SOCKET (-1)
#define SOCKET_ERROR (-1)
#endif

#if USE_OPENSSL
#include <openssl/crypto.h>
#include <openssl/ssl.h>
#include <openssl/err.h>
#include <openssl/evp.h>
#include <openssl/x509v3.h>
// #if (OPENSSL_VERSION_NUMBER >= 0x30000000L && !defined SSL_get_peer_certificate)
// #if OPENSSL_VERSION_NUMBER >= 0x30000000L
// #define SSL_get_peer_certificate(s) SSL_get1_peer_certificate(s)
// #endif
#else
typedef void SSL;
typedef void SSL_CTX;
#endif

#include <optional>
#include <cassert>
#include "base64.h"

#define USER_AGENT "Generic Web Client"

#ifdef min
#undef min
#endif
#ifdef max
#undef max
#endif

namespace {

class Socket {
	socket_t fd_ = INVALID_SOCKET;
public:
	explicit Socket(socket_t fd = INVALID_SOCKET) : fd_(fd) {}
	~Socket() { if (fd_ != INVALID_SOCKET) closesocket(fd_); }
	Socket(Socket const &) = delete;
	Socket &operator=(Socket const &) = delete;
	Socket(Socket &&other) noexcept : fd_(std::exchange(other.fd_, INVALID_SOCKET)) {}
	Socket &operator=(Socket &&other) noexcept
	{
		std::swap(fd_, other.fd_);
		return *this;
	}
	socket_t get() const { return fd_; }
	void set_nonblocking()
	{
#ifdef _WIN32
		u_long mode = 1;
		bool ok = ioctlsocket(fd_, FIONBIO, &mode) == 0;
#else
		int flags = fcntl(fd_, F_GETFL, 0);
		bool ok = flags >= 0 && fcntl(fd_, F_SETFL, flags | O_NONBLOCK) == 0;
#endif
		if (!ok) throw InetClient::Error("Socket mode change failed", InetClient::Error::Network);
	}
};

#ifdef _WIN32
using PollFd = WSAPOLLFD;
int socket_error() { return WSAGetLastError(); }
bool interrupted(int e) { return e == WSAEINTR; }
#else
using PollFd = pollfd;
int socket_error() { return errno; }
bool interrupted(int e) { return e == EINTR; }
#endif

using TlsSession = std::unique_ptr<SSL, decltype(&SSL_free)>;

constexpr size_t MAX_CHUNK_HEADER_VALUE = 10 * 1024 * 1024; // 10 MB
constexpr size_t MAX_CHUNK_TOTAL_SIZE   = 100 * 1024 * 1024; // 100 MB
constexpr size_t MAX_CHUNK_LINE_LENGTH  = 4096;

bool header_contains_newline(std::string const &s)
{
	return s.find('\r') != std::string::npos || s.find('\n') != std::string::npos;
}

void vappend(std::vector<char> *vec, char const *begin, char const *end)
{
	vec->insert(vec->end(), begin, end);
}

void vappend(std::vector<char> *vec, char const *p, size_t n)
{
	vappend(vec, p, p + n);
}

void vappend(std::vector<char> *vec, std::string_view const &s)
{
	vappend(vec, s.data(), s.size());
}

std::string_view trimmed(const std::string_view &s)
{
	size_t i = 0;
	size_t j = s.size();
	while (i < j && std::isspace((unsigned char)s[i])) i++;
	while (i < j && std::isspace((unsigned char)s[j - 1])) j--;
	return s.substr(i, j - i);
}

int x_stricmp(char const *s1, char const *s2)
{
#ifdef _WIN32
	return ::stricmp(s1, s2);
#else
	return ::strcasecmp(s1, s2);
#endif
}

int x_strnicmp(char const *s1, char const *s2, size_t n)
{
#ifdef _WIN32
	return ::strnicmp(s1, s2, n);
#else
	return ::strncasecmp(s1, s2, n);
#endif
}

#if defined(_WIN32) && USE_OPENSSL
bool add_windows_certificate(HCERTSTORE store, X509 *certificate, PCCERT_CONTEXT *out = nullptr)
{
	unsigned char *der = nullptr;
	int size = i2d_X509(certificate, &der);
	bool added = size > 0 && CertAddEncodedCertificateToStore(store, X509_ASN_ENCODING,
			der, static_cast<DWORD>(size), CERT_STORE_ADD_ALWAYS, out);
	OPENSSL_free(der);
	return added;
}

int verify_windows_certificate(X509_STORE_CTX *context)
{
	auto *ssl = static_cast<SSL *>(X509_STORE_CTX_get_ex_data(context, SSL_get_ex_data_X509_STORE_CTX_idx()));
	char const *hostname = ssl ? SSL_get_servername(ssl, TLSEXT_NAMETYPE_host_name) : nullptr;
	wchar_t wide_hostname[256];
	if (!hostname || !MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, hostname, -1,
			wide_hostname, static_cast<int>(std::size(wide_hostname)))) {
		return X509_V_ERR_HOSTNAME_MISMATCH;
	}

	X509 *certificate = X509_STORE_CTX_get0_cert(context);
	if (!certificate) return X509_V_ERR_APPLICATION_VERIFICATION;

	// Retain OpenSSL's DNS wildcard rules and require an IP SAN for IP literals.
	IN_ADDR ipv4;
	IN6_ADDR ipv6;
	if (InetPtonA(AF_INET, hostname, &ipv4) == 1 || InetPtonA(AF_INET6, hostname, &ipv6) == 1) {
		if (X509_check_ip_asc(certificate, hostname, 0) != 1) return X509_V_ERR_IP_ADDRESS_MISMATCH;
	} else if (X509_check_host(certificate, hostname, 0, X509_CHECK_FLAG_NO_PARTIAL_WILDCARDS, nullptr) != 1) {
		return X509_V_ERR_HOSTNAME_MISMATCH;
	}

	auto close_store = [](HCERTSTORE store) { CertCloseStore(store, 0); };
	std::unique_ptr<void, decltype(close_store)> issuers(CertOpenStore(CERT_STORE_PROV_MEMORY, 0, 0, 0, nullptr), close_store);
	if (!issuers) return X509_V_ERR_STORE_LOOKUP;

	PCCERT_CONTEXT leaf_context = nullptr;
	if (!add_windows_certificate(issuers.get(), certificate, &leaf_context)) return X509_V_ERR_APPLICATION_VERIFICATION;
	std::unique_ptr<CERT_CONTEXT const, decltype(&CertFreeCertificateContext)> leaf(leaf_context, CertFreeCertificateContext);

	STACK_OF(X509) *untrusted = X509_STORE_CTX_get0_untrusted(context);
	for (int i = 0; i < sk_X509_num(untrusted); i++) {
		X509 *issuer = sk_X509_value(untrusted, i);
		if (issuer != certificate && !add_windows_certificate(issuers.get(), issuer)) return X509_V_ERR_APPLICATION_VERIFICATION;
	}

	char server_auth[] = szOID_PKIX_KP_SERVER_AUTH;
	char *usages[] = {server_auth};
	CERT_CHAIN_PARA chain_parameters{};
	chain_parameters.cbSize = sizeof(chain_parameters);
	chain_parameters.RequestedUsage.Usage = {1, usages};
	PCCERT_CHAIN_CONTEXT chain_context = nullptr;
	// Keep certificate verification from issuing network requests of its own.
	if (!CertGetCertificateChain(nullptr, leaf.get(), nullptr, issuers.get(), &chain_parameters,
			CERT_CHAIN_CACHE_ONLY_URL_RETRIEVAL, nullptr, &chain_context)) {
		return X509_V_ERR_STORE_LOOKUP;
	}
	std::unique_ptr<CERT_CHAIN_CONTEXT const, decltype(&CertFreeCertificateChain)> chain(chain_context, CertFreeCertificateChain);

	SSL_EXTRA_CERT_CHAIN_POLICY_PARA tls_policy{};
	tls_policy.cbSize = sizeof(tls_policy);
	tls_policy.dwAuthType = AUTHTYPE_SERVER;
	tls_policy.pwszServerName = wide_hostname;
	CERT_CHAIN_POLICY_PARA policy{};
	policy.cbSize = sizeof(policy);
	policy.pvExtraPolicyPara = &tls_policy;
	CERT_CHAIN_POLICY_STATUS status{};
	status.cbSize = sizeof(status);
	if (!CertVerifyCertificateChainPolicy(CERT_CHAIN_POLICY_SSL, chain.get(), &policy, &status)) {
		return X509_V_ERR_APPLICATION_VERIFICATION;
	}
	if (chain->TrustStatus.dwErrorStatus & CERT_TRUST_IS_EXPLICIT_DISTRUST) return X509_V_ERR_CERT_REJECTED;
	switch (static_cast<HRESULT>(status.dwError)) {
	case ERROR_SUCCESS: return X509_V_OK;
	case CERT_E_UNTRUSTEDROOT:
	case CERT_E_CHAINING: return X509_V_ERR_UNABLE_TO_GET_ISSUER_CERT_LOCALLY;
	case CERT_E_CN_NO_MATCH: return X509_V_ERR_HOSTNAME_MISMATCH;
	case CERT_E_EXPIRED: return X509_V_ERR_CERT_HAS_EXPIRED;
	case CERT_E_WRONG_USAGE: return X509_V_ERR_INVALID_PURPOSE;
	case CERT_E_REVOKED: return X509_V_ERR_CERT_REVOKED;
	case TRUST_E_EXPLICIT_DISTRUST: return X509_V_ERR_CERT_REJECTED;
	case TRUST_E_CERT_SIGNATURE: return X509_V_ERR_CERT_SIGNATURE_FAILURE;
	default: return X509_V_ERR_APPLICATION_VERIFICATION;
	}
}

int verify_server_certificate(X509_STORE_CTX *context, void *)
{
	int error = verify_windows_certificate(context);
	if (error == X509_V_ERR_UNABLE_TO_GET_ISSUER_CERT_LOCALLY) {
		// Preserve PEM trust configured through the OpenSSL paths or load_cacert().
		return X509_verify_cert(context) == 1;
	}
	X509_STORE_CTX_set_error(context, error);
	return error == X509_V_OK;
}
#endif

} // namespace

// One absolute deadline per transfer, including all retries and address candidates.
struct WebRequestState {
	using Clock = std::chrono::steady_clock;
	using Error = InetClient::Error;
	using Stage = Error::Stage;
	WebClient::RequestOption const &options;
	Clock::time_point deadline;
	Clock::time_point connect_deadline;
	Stage stage = Stage::Resolve;

	explicit WebRequestState(WebClient::RequestOption const &opt) : options(opt)
	{
		const auto start = Clock::now();
		auto limit = [start](int ms) {
			return ms == 0 ? Clock::time_point::max() : start + std::chrono::milliseconds(ms);
		};
		deadline = limit(opt.timeout_ms);
		connect_deadline = std::min(deadline, limit(opt.connect_timeout_ms));
	}

	int remaining_ms() const
	{
		if (options.cancelled && options.cancelled->load()) throw Error("Request cancelled", Error::Cancelled);
		const auto end = stage == Stage::Send || stage == Stage::Receive ? deadline : connect_deadline;
		const auto now = Clock::now();
		if (now >= end) throw Error("Request timed out", Error::Timeout);
		const int cap = options.cancelled ? 25 : std::numeric_limits<int>::max();
		if (end == Clock::time_point::max()) return cap;
		return (int)std::min<int64_t>(cap, std::chrono::ceil<std::chrono::milliseconds>(end - now).count());
	}

	void enter(Stage next)
	{
		stage = next;
		remaining_ms();
	}

	bool poll_once(PollFd *fds, int count, int max_ms) const
	{
		int ms = std::min(max_ms, remaining_ms());
#ifdef _WIN32
		int n = WSAPoll(fds, count, ms);
#else
		int n = poll(fds, count, ms);
#endif
		if (n < 0 && !interrupted(socket_error())) throw Error("Socket wait failed", Error::Network);
		remaining_ms();
		return n > 0;
	}

	void wait(socket_t fd, short events) const
	{
		PollFd poll_fd{fd, events, 0};
		while (!poll_once(&poll_fd, 1, std::numeric_limits<int>::max())) {}
	}
};

struct WebContext::Private {
	WebClient::HttpVersion http_version = WebClient::HTTP_1_0;
	SSL_CTX *ctx = nullptr;
	bool use_keep_alive = false;
	WebProxy http_proxy;
	WebProxy https_proxy;
	bool allow_http_proxy_fallback = true;
	static thread_local bool broken_pipe;
	bool strict_certificate_verification = true;
	size_t trust_revision = 0;
};

thread_local bool WebContext::Private::broken_pipe = false;

struct WebClient::Private {
	std::vector<std::string> request_header;
	InetClient::Error error;
	InetClient::Response response;
	WebContext *webcx;
	WebClient::HttpVersion http_version = WebClient::HTTP_1_0;
	// The same proxy socket can represent different origin or tunnel sessions.
	// Include custom headers and the query because API credentials may be in either.
	struct ConnectionKey {
		std::string host;
		int port;
		bool tls;
		HttpVersion version;
		WebProxy proxy;
		bool strict;
		size_t trust_revision;
		std::vector<std::string> headers;
		std::string query;
		bool operator==(ConnectionKey const &) const = default;
	};
	std::optional<ConnectionKey> idle;
	bool keep_alive = false;
	Socket sock;
	TlsSession ssl{nullptr, SSL_free};
};

WebClient::WebClient(WebContext *webcx)
	: m(new Private)
{
	assert(webcx);
	m->webcx = webcx;
	set_http_version(m->webcx->m->http_version);
}

WebClient::~WebClient()
{
	close();
	delete m;
}

void WebClient::set_http_version(HttpVersion httpver)
{
	m->http_version = httpver;
}

void WebClient::initialize()
{
#ifdef _WIN32
	static bool initialized = false;
	
	// Prevent multiple initialization
	if (!initialized) {
		WSADATA wsaData;
		WORD wVersionRequested;
		wVersionRequested = MAKEWORD(2, 2); // Request version 2.2 for better compatibility
		if (WSAStartup(wVersionRequested, &wsaData) == 0) {
			atexit(cleanup);
			initialized = true;
		}
	}
#endif

#if USE_OPENSSL
	// Thread-safe OpenSSL initialization
	static bool ssl_initialized = false;
	if (!ssl_initialized) {
		OpenSSL_add_all_algorithms();
		ssl_initialized = true;
	}
#endif
}

void WebClient::cleanup()
{
#if USE_OPENSSL
	ERR_free_strings();
#endif
#ifdef _WIN32
	WSACleanup();
#endif
}

void WebClient::reset()
{
	m->error = {};
	m->response = {};
}

void WebClient::output_debug_string(char const *str)
{
	if (0) {
#ifdef _WIN32
		OutputDebugStringA(str);
#else
		fwrite(str, 1, strlen(str), stderr);
#endif
	}
}

void WebClient::output_debug_strings(std::vector<std::string> const &vec)
{
	for (std::string const &s : vec) {
		output_debug_string((s + '\n').c_str());
	}
}

InetClient::Error const &WebClient::error() const
{
	return m->error;
}

void WebClient::clear_error()
{
	m->error = {};
}

int WebClient::get_port(InetClient::URL const *url)
{
	if (url->port() > 0) return url->port();
	if (url->scheme() == "socks5") return 1080;
	return url->is_ssl() ? 443 : 80;
}

static inline std::string to_s(size_t n)
{
	char tmp[32]; // Sufficient for size_t on 64-bit systems
	snprintf(tmp, sizeof(tmp), "%zu", n); // Use %zu for size_t and prevent buffer overflow
	return tmp;
}

static std::string http_host(std::string const &host)
{
	return host.find(':') == std::string::npos ? host : "[" + host + "]";
}

void WebClient::set_default_header(InetClient::Request const &url, InetClient::Post const *postdata, RequestOption const &opt)
{
	std::vector<std::string> header;
	auto AddHeader = [&](std::string const &s){
		size_t i = s.find(':');
		if (i != std::string::npos) {
			std::string name(trimmed(std::string_view(s).substr(0, i)));
			if (x_stricmp(name.c_str(), "Proxy-Authorization") == 0) return;
			auto it = std::find_if(header.begin(), header.end(), [&](std::string const &h){
					return h.size() > i && x_strnicmp(h.c_str(), name.c_str(), i) == 0 && h[i] == ':';
					});
			if (it != header.end()) {
				header.erase(it);
			}
			header.push_back(s);
		}
	};
	std::string host = http_host(url.url().host());
	if (url.url().port()) host += ":" + std::to_string(url.url().port());
	AddHeader("Host: " + host);
	AddHeader("User-Agent: " USER_AGENT);
	AddHeader("Accept: */*");
	if (opt.keep_alive) {
		AddHeader("Connection: keep-alive");
	} else {
		AddHeader("Connection: close");
	}
	if (postdata) {
		AddHeader("Content-Length: " + to_s(postdata->data.size()));
		std::string ct = "Content-Type: ";
		if (postdata->content_type.empty()) {
			ct += ContentType::APPLICATION_OCTET_STREAM;
		} else if (postdata->content_type == ContentType::MULTIPART_FORM_DATA) {
			ct += postdata->content_type;
			if (!postdata->boundary.empty()) {
				ct += "; boundary=";
				ct += postdata->boundary;
			}
		} else {
			ct += postdata->content_type;
		}
		AddHeader(ct);
	}
	if (url.auth().type == InetClient::Authorization::Basic) {
		std::string s = url.auth().uid + ':' + url.auth().pwd;
		AddHeader("Authorization: Basic " + base64_encode(s));
	}
	for (std::string const &h : url.headers()) {
		AddHeader(h);
	}
	m->request_header = std::move(header);
}

static std::string proxy_authorization(WebProxy const &proxy)
{
	if (proxy.user.empty()) return {};
	return "Proxy-Authorization: Basic " + base64_encode(proxy.user + ":" + proxy.password) + "\r\n";
}

std::string WebClient::make_http_request(InetClient::Request const &url, InetClient::Post const *postdata, WebProxy const *proxy, bool https)
{
	std::string str;

	str = postdata ? "POST " : "GET ";

	// Fragments are client-side only. Leave escaped path and query bytes intact.
	const bool forward = proxy && !proxy->socks5() && !https;
	const auto &target = forward ? url.url().full_request() : url.url().path();
	str.append(target, 0, target.find('#'));
	str += m->http_version == HTTP_1_1 ? " HTTP/1.1\r\n" : " HTTP/1.0\r\n";

	if (forward) str += proxy_authorization(*proxy);
	for (std::string const &s: m->request_header) {
		str += s;
		str += "\r\n";
	}

	str += "\r\n";
	return str;
}

namespace {

// OpenSSL can write even during SSL_read. Keep SIGPIPE local to this transfer
// and consume only a newly pending signal before restoring the caller's mask.
#ifdef __linux__
class BlockSigPipe {
	sigset_t set_, old_;
	bool consume_ = false;
public:
	BlockSigPipe()
	{
		sigemptyset(&set_);
		sigaddset(&set_, SIGPIPE);
		if (pthread_sigmask(SIG_BLOCK, &set_, &old_) != 0) {
			throw InetClient::Error("Cannot block SIGPIPE", InetClient::Error::Network);
		}
		sigset_t pending;
		consume_ = !sigismember(&old_, SIGPIPE) && sigpending(&pending) == 0 && !sigismember(&pending, SIGPIPE);
	}
	~BlockSigPipe()
	{
		if (consume_) {
			timespec zero{};
			while (sigtimedwait(&set_, nullptr, &zero) < 0 && errno == EINTR) {}
		}
		pthread_sigmask(SIG_SETMASK, &old_, nullptr);
	}
};
#endif

template<class Operation>
int socket_io(WebRequestState const &state, socket_t fd, short events, Operation operation)
{
	for (;;) {
		state.remaining_ms();
		int n = operation();
		if (n >= 0) return n;
		int error = socket_error();
		if (interrupted(error)) continue;
#ifdef _WIN32
		bool blocked = error == WSAEWOULDBLOCK;
#else
		bool blocked = error == EAGAIN || error == EWOULDBLOCK;
#endif
		if (!blocked) throw InetClient::Error("Socket I/O failed", InetClient::Error::Network);
		state.wait(fd, events);
	}
}

template<class Operation>
int tls_io(WebRequestState const &state, socket_t fd, SSL *ssl, Operation operation)
{
	for (;;) {
		state.remaining_ms();
		ERR_clear_error();
		int n = operation();
		if (n > 0) return n;
		switch (SSL_get_error(ssl, n)) {
		case SSL_ERROR_WANT_READ:
			state.wait(fd, POLLIN);
			break;
		case SSL_ERROR_WANT_WRITE:
			state.wait(fd, POLLOUT);
			break;
		case SSL_ERROR_ZERO_RETURN:
			if (state.stage == InetClient::Error::Stage::Receive) return 0;
			throw InetClient::Error("TLS connection closed", InetClient::Error::SSL);
		case SSL_ERROR_SYSCALL:
			if (n < 0 && interrupted(socket_error())) break;
			throw InetClient::Error("TLS I/O failed", InetClient::Error::SSL);
		default:
			if (SSL_get_verify_result(ssl) != X509_V_OK) {
				throw InetClient::Error("Certificate verification failed", InetClient::Error::Security);
			}
			throw InetClient::Error("TLS protocol error", InetClient::Error::SSL);
		}
	}
}

void send_all(WebRequestState const &state, socket_t fd, SSL *ssl, char const *ptr, size_t len)
{
	while (len) {
		const int count = (int)std::min<size_t>(len, 16384);
		int n = ssl
			? tls_io(state, fd, ssl, [&] { return SSL_write(ssl, ptr, count); })
			: socket_io(state, fd, POLLOUT, [&] { return send(fd, ptr, count, 0); });
		if (n <= 0) throw InetClient::Error("Send failed", InetClient::Error::Network);
		ptr += n;
		len -= n;
	}
}

constexpr size_t max_header_size = 64 * 1024;

int http_status(std::string_view line)
{
	int status = 0;
	if ((!line.starts_with("HTTP/1.0 ") && !line.starts_with("HTTP/1.1 ")) ||
	        line.size() < 12 || (line.size() > 12 && line[12] != ' ') ||
	        std::from_chars(line.data() + 9, line.data() + 12, status).ptr != line.data() + 12 ||
	        status < 100 || status > 599) {
		throw InetClient::Error("Invalid HTTP status", InetClient::Error::Protocol);
	}
	return status;
}

// Read exactly one SOCKS5 field. Do not consume bytes belonging to the tunnel.
std::string proxy_read(WebRequestState const &state, socket_t fd, int size)
{
	std::string bytes(size, '\0');
	int pos = 0;
	while (pos < size) {
		int n = socket_io(state, fd, POLLIN, [&] { return recv(fd, bytes.data() + pos, size - pos, 0); });
		if (n <= 0) throw InetClient::Error("Incomplete SOCKS5 response", InetClient::Error::Protocol);
		pos += n;
	}
	return bytes;
}

void socks5_connect(WebRequestState &state, socket_t fd, WebProxy const &proxy, std::string const &host, int port)
{
	using Error = InetClient::Error;
	state.enter(Error::Stage::Proxy);
	auto send_packet = [&](std::string const &bytes) {
		send_all(state, fd, nullptr, bytes.data(), bytes.size());
	};
	const bool auth = !proxy.user.empty();
	if (proxy.user.empty() != proxy.password.empty() || proxy.user.size() > 255 || proxy.password.size() > 255) {
		throw Error("Invalid SOCKS5 credentials", Error::ProxyAuthenticationRequired);
	}

	std::string request("\x05\x01\x00", 3);
	unsigned char address[16];
	if (inet_pton(AF_INET, host.c_str(), address) == 1) {
		request += '\x01';
		request.append(reinterpret_cast<char *>(address), 4);
	} else if (inet_pton(AF_INET6, host.c_str(), address) == 1) {
		request += '\x04';
		request.append(reinterpret_cast<char *>(address), 16);
	} else {
		// Domain names are resolved by the proxy, never by the local resolver.
		if (host.empty() || host.size() > 255 || host.find(':') != std::string::npos) {
			throw Error("Invalid SOCKS5 destination", Error::Protocol);
		}
		request += '\x03';
		request += static_cast<char>(host.size());
		request += host;
	}
	request += static_cast<char>(port >> 8);
	request += static_cast<char>(port & 255);

	// Offer only the configured method. Never downgrade an authenticated session.
	const char method = auth ? 2 : 0;
	send_packet({'\x05', '\x01', method});
	auto choice = proxy_read(state, fd, 2);
	if (choice[0] != 5) throw Error("Invalid SOCKS5 version", Error::Protocol);
	if (choice[1] != method) throw Error("SOCKS5 method rejected", Error::ProxyAuthenticationRequired);
	if (auth) {
		send_packet(std::string(1, '\x01') + static_cast<char>(proxy.user.size()) + proxy.user
		            + static_cast<char>(proxy.password.size()) + proxy.password);
		auto reply = proxy_read(state, fd, 2);
		if (reply[0] != 1 || reply[1] != 0) throw Error("SOCKS5 authentication failed", Error::ProxyAuthenticationRequired);
	}

	send_packet(request);
	const auto reply = proxy_read(state, fd, 4);
	if (reply[0] != 5 || reply[2] != 0) throw Error("Invalid SOCKS5 reply", Error::Protocol);
	if (reply[1] != 0) throw Error("SOCKS5 connection failed", reply[1] == 5 ? Error::ConnectionRefused : Error::Network);
	int length = 0;
	switch (reply[3]) {
	case 1: length = 4; break;
	case 4: length = 16; break;
	case 3: length = static_cast<unsigned char>(proxy_read(state, fd, 1)[0]); break;
	}
	if (!length) throw Error("Invalid SOCKS5 bound address", Error::Protocol);
	proxy_read(state, fd, length + 2);
}

void connect_tunnel(WebRequestState const &state, socket_t sock, WebProxy const &proxy, std::string const &target)
{
	const auto request = "CONNECT " + target + " HTTP/1.1\r\nHost: " + target + "\r\n"
	        + proxy_authorization(proxy) + "\r\n";
	send_all(state, sock, nullptr, request.data(), request.size());

	std::string response;
	for (;;) {
		char buffer[4096];
		const auto previous = response.size();
		const int n = socket_io(state, sock, POLLIN, [&] { return recv(sock, buffer, sizeof(buffer), 0); });
		if (n <= 0) throw InetClient::Error("Incomplete CONNECT response", InetClient::Error::Network);
		response.append(buffer, n);
		const auto end = response.find("\r\n\r\n", previous > 3 ? previous - 3 : 0);
		if (end != std::string::npos && end + 4 <= max_header_size) {
			const int status = http_status(std::string_view(response).substr(0, response.find("\r\n")));
			if (status == 407) throw InetClient::Error("Proxy authentication required", InetClient::Error::ProxyAuthenticationRequired);
			if (status / 100 != 2) throw InetClient::Error("Proxy CONNECT failed", InetClient::Error::HTTP);
			if (end + 4 != response.size()) throw InetClient::Error("Unexpected CONNECT payload", InetClient::Error::Protocol);
			return;
		}
		if (response.size() >= max_header_size) throw InetClient::Error("CONNECT headers too large", InetClient::Error::Protocol);
	}
}

using Error = InetClient::Error;

[[noreturn]] void invalid_response()
{
	throw Error("Invalid or incomplete HTTP response", Error::Protocol);
}

void check_body_size(size_t current, size_t additional, size_t limit)
{
	if (limit && (current > limit || additional > limit - current)) {
		throw Error("Response too large", Error::ResponseTooLarge);
	}
}

size_t parse_size(std::string_view value, int base)
{
	size_t size = 0;
	const auto end = value.data() + value.size();
	const auto result = std::from_chars(value.data(), end, size, base);
	if (result.ec != std::errc{} || result.ptr != end) invalid_response();
	return size;
}

// Only retain decoded payload bytes. Framing and partial lines have separate
// bounds, even for a response consisting entirely of very small chunks.
class ResponseReader {
	std::function<int(char *, int)> receive;
	char buffer[16384];
	std::string_view pending;
	std::vector<char> &body;
	WebClient::RequestOption const &options;

	bool available()
	{
		if (!pending.empty()) return true;
		const int n = receive(buffer, sizeof(buffer));
		if (n < 0) throw Error("Receive failed", Error::Network);
		pending = std::string_view(buffer, n);
		return n != 0;
	}
public:
	ResponseReader(std::function<int(char *, int)> receive, std::vector<char> &body, WebClient::RequestOption const &options)
		: receive(std::move(receive)), body(body), options(options) {}

	std::string line(size_t limit)
	{
		std::string result;
		while (available()) {
			auto n = pending.find('\n');
			const bool complete = n != std::string_view::npos;
			n = complete ? n + 1 : pending.size();
			if (n > limit - result.size()) invalid_response();
			result.append(pending.data(), n);
			pending.remove_prefix(n);
			if (complete) {
				if (!result.ends_with("\r\n")) invalid_response();
				result.resize(result.size() - 2);
				if (result.find_first_of("\r\0", 0, 2) != std::string::npos) invalid_response();
				return result;
			}
		}
		invalid_response();
	}

	void read_body(std::optional<size_t> remaining)
	{
		if (remaining) check_body_size(body.size(), *remaining, options.max_response_size);
		while ((!remaining || *remaining) && available()) {
			const auto n = std::min(pending.size(), remaining.value_or(pending.size()));
			check_body_size(body.size(), n, options.max_response_size);
			body.insert(body.end(), pending.data(), pending.data() + n);
			pending.remove_prefix(n);
			if (remaining) *remaining -= n;
			if (options.handler) options.handler->checkContent(body.data(), body.size());
		}
		if (remaining && *remaining) invalid_response();
	}

	void read_chunks()
	{
		for (;;) {
			const auto header = line(MAX_CHUNK_LINE_LENGTH);
			const auto digits = std::string_view(header).substr(0, header.find(';'));
			const auto size = parse_size(digits, 16);
			if (!size) break;
			check_body_size(body.size(), size, options.max_response_size);
			if (size > MAX_CHUNK_HEADER_VALUE || size > MAX_CHUNK_TOTAL_SIZE - body.size()) invalid_response();
			read_body(size);
			if (!line(2).empty()) invalid_response();
		}
		size_t left = max_header_size;
		for (;;) {
			const auto trailer = line(std::min(left, MAX_CHUNK_LINE_LENGTH));
			if (trailer.empty()) return;
			if (trailer.find(':') == std::string::npos || trailer.front() == ':') invalid_response();
			left -= trailer.size() + 2;
		}
	}

	void finish() const
	{
		if (!pending.empty()) invalid_response();
	}
};

} // namespace

static bool has_connection_token(std::string_view list, std::string_view token)
{
	for (;;) {
		const auto comma = list.find(',');
		const auto item = trimmed(list.substr(0, comma));
		if (item.size() == token.size() && x_strnicmp(item.data(), token.data(), token.size()) == 0) return true;
		if (comma == list.npos) return false;
		list.remove_prefix(comma + 1);
	}
}

void WebClient::receive_(RequestOption const &opt, std::function<int(char *, int)> receive)
{
	auto &response = m->response;
	ResponseReader reader(std::move(receive), response.content, opt);
	size_t left = max_header_size;
	auto next_line = [&] {
		auto line = reader.line(left);
		left -= line.size() + 2;
		return line;
	};
	// Skip interim responses, keeping a single header budget for the exchange.
	do {
		response.header.clear();
		response.header.push_back(next_line());
		const auto &status = response.header.front();
		response.code = http_status(status);
		response.version = {1, unsigned(status[7] - '0')};
		if (response.code == 101) invalid_response();
		if (response.code == 407) throw Error("Proxy authentication required", Error::ProxyAuthenticationRequired);
		for (;;) {
			auto line = next_line();
			if (line.empty()) break;
			response.header.push_back(std::move(line));
		}
	} while (response.code < 200);

	std::optional<size_t> length;
	bool chunked = false, keep = false, close = false;
	for (size_t i = 1; i < response.header.size(); ++i) {
		const std::string_view line = response.header[i];
		const auto colon = line.find(':');
		if (!colon || colon == line.npos || line.find_first_of(" \t") < colon) invalid_response();
		const auto name = line.substr(0, colon);
		const auto value = trimmed(line.substr(colon + 1));
		auto is = [](std::string_view a, std::string_view b) {
			return a.size() == b.size() && x_strnicmp(a.data(), b.data(), a.size()) == 0;
		};
		if (is(name, "Content-Length")) {
			if (length) invalid_response();
			length = parse_size(value, 10);
		} else if (is(name, "Transfer-Encoding")) {
			if (chunked || !is(value, "chunked")) invalid_response();
			chunked = true;
		} else if (is(name, "Connection")) {
			keep |= has_connection_token(value, "keep-alive");
			close |= has_connection_token(value, "close");
		}
	}
	if (length && chunked) invalid_response();
	const bool persistent = m->http_version == HTTP_1_1 && response.version.lo == 1;
	m->keep_alive = m->keep_alive && (persistent || keep) && !close;
	if (opt.handler) opt.handler->checkHeader(this);
	if (response.code != 204 && response.code != 304) {
		if (chunked) {
			reader.read_chunks();
		} else {
			if (!length) m->keep_alive = false;
			reader.read_body(length);
		}
	}
	reader.finish();
}

namespace {

using Stage = Error::Stage;

struct Address {
	sockaddr_storage bytes{};
	int length = 0;
};

struct Lookup {
	std::mutex mutex;
	std::condition_variable changed;
	std::vector<Address> ready;
	int pending = 0;
};

// getaddrinfo has no portable cancellation. Only DNS runs outside the caller:
// workers own their input and output, never a client, socket or request reference.
// No backlog: at most eight pairs of lookups can outlive their requests.
std::atomic<int> active_lookups{0};

void resolve_family(std::shared_ptr<Lookup> lookup, std::string host, int family, int port)
{
	addrinfo hints{};
	hints.ai_family = family;
	hints.ai_socktype = SOCK_STREAM;
	hints.ai_flags = AI_NUMERICSERV;
	addrinfo *list = nullptr;
	try {
		if (getaddrinfo(host.c_str(), std::to_string(port).c_str(), &hints, &list) == 0) {
			std::unique_ptr<addrinfo, decltype(&freeaddrinfo)> owner(list, freeaddrinfo);
			std::lock_guard lock(lookup->mutex);
			for (auto *it = list; it && lookup->ready.size() < 32; it = it->ai_next) {
				if (!it->ai_addr || it->ai_addrlen > sizeof(sockaddr_storage)) continue;
				Address address;
				address.length = (int)it->ai_addrlen;
				memcpy(&address.bytes, it->ai_addr, address.length);
				lookup->ready.push_back(address);
			}
		}
	} catch (std::bad_alloc const &) {
		// Publish completion even if no addresses could be stored.
	}
	{
		std::lock_guard lock(lookup->mutex);
		--lookup->pending;
	}
	--active_lookups;
	lookup->changed.notify_one();
}

std::shared_ptr<Lookup> resolve_host(std::string const &host, int port, WebRequestState &state)
{
	state.enter(Stage::Resolve);
	auto lookup = std::make_shared<Lookup>();
	Address literal;
	auto *v4 = reinterpret_cast<sockaddr_in *>(&literal.bytes);
	auto *v6 = reinterpret_cast<sockaddr_in6 *>(&literal.bytes);
	if (inet_pton(AF_INET, host.c_str(), &v4->sin_addr) == 1) {
		v4->sin_family = AF_INET;
		v4->sin_port = htons(port);
		literal.length = sizeof(*v4);
	} else if (inet_pton(AF_INET6, host.c_str(), &v6->sin6_addr) == 1) {
		v6->sin6_family = AF_INET6;
		v6->sin6_port = htons(port);
		literal.length = sizeof(*v6);
	}
	if (literal.length) {
		lookup->ready.push_back(literal);
		return lookup;
	}

	// Reserve both slots before starting either family. A stalled resolver
	// cannot cause unbounded thread creation, even with repeated cancellations.
	if (active_lookups.fetch_add(2) > 14) {
		active_lookups -= 2;
		throw Error("DNS resolver busy", Error::ResolveFailed);
	}
	lookup->pending = 2;
	int unstarted = 2;
	try {
		for (int family : {AF_INET6, AF_INET}) {
			std::thread worker(resolve_family, lookup, host, family, port);
			--unstarted;
			worker.detach();
		}
	} catch (...) {
		active_lookups -= unstarted;
		throw Error("DNS worker unavailable", Error::ResolveFailed);
	}
	return lookup;
}

bool connecting(int error)
{
#ifdef _WIN32
	return error == WSAEWOULDBLOCK || error == WSAEINPROGRESS;
#else
	return error == EINPROGRESS || error == EINTR;
#endif
}

Socket inet_connect(std::string const &host, int port, WebRequestState &state)
{
	if (host.empty()) throw Error("Missing connection host", Error::Protocol);
	auto lookup = resolve_host(host, port, state);
	std::vector<Socket> candidates;
	std::vector<PollFd> fds;
	int last_error = 0;
	bool resolved = false;
	for (;;) {
		std::vector<Address> addresses;
		bool pending;
		{
			std::unique_lock lock(lookup->mutex);
			if (candidates.empty() && lookup->pending && lookup->ready.empty()) {
				state.enter(Stage::Resolve);
				lookup->changed.wait_for(lock, std::chrono::milliseconds(state.remaining_ms()));
				continue;
			}
			pending = lookup->pending != 0;
			addresses.swap(lookup->ready);
		}
		if (!addresses.empty()) resolved = true;
		state.remaining_ms();
		if (!resolved) throw Error("DNS lookup failed", Error::ResolveFailed);
		state.enter(Stage::Connect);
		for (auto const &address : addresses) {
			state.remaining_ms();
			Socket candidate(socket(address.bytes.ss_family, SOCK_STREAM, IPPROTO_TCP));
			if (candidate.get() == INVALID_SOCKET) continue;
			candidate.set_nonblocking();
			if (connect(candidate.get(), reinterpret_cast<sockaddr const *>(&address.bytes), address.length) == 0) {
				return candidate;
			}
			last_error = socket_error();
			if (!connecting(last_error)) continue;
			fds.push_back({candidate.get(), POLLOUT, 0});
			candidates.push_back(std::move(candidate));
		}
		if (candidates.empty()) {
			if (pending) continue;
			break;
		}
		// Wake periodically only while a second family may still become ready.
		if (!state.poll_once(fds.data(), (int)fds.size(), pending ? 25 : std::numeric_limits<int>::max())) continue;
		for (size_t i = fds.size(); i-- > 0;) {
			if (!fds[i].revents) continue;
			int error = 0;
#ifdef _WIN32
			int size = sizeof(error);
#else
			socklen_t size = sizeof(error);
#endif
			if (getsockopt(fds[i].fd, SOL_SOCKET, SO_ERROR, reinterpret_cast<char *>(&error), &size) == 0 && !error) {
				return std::move(candidates[i]);
			}
			last_error = error;
			fds.erase(fds.begin() + i);
			candidates.erase(candidates.begin() + i);
		}
	}
#ifdef _WIN32
	constexpr int refused = WSAECONNREFUSED;
#else
	constexpr int refused = ECONNREFUSED;
#endif
	throw Error("Connect failed", last_error == refused ? Error::ConnectionRefused : Error::Network);
}

} // namespace

bool WebClient::http_getpost(InetClient::Request const &request, InetClient::Post const *postdata, WebRequestState &state)
{
	auto const &opt = state.options;
	clear_error();

	InetClient::Request server_req;

	WebProxy const *proxy = m->webcx->http_proxy();
	if (proxy) {
		server_req = InetClient::Request(proxy->server);
	} else {
		server_req = request;
	}

	std::string hostname = server_req.url().host();
	int port = get_port(&server_req.url());

	Socket connection = std::move(m->sock);
	if (connection.get() == INVALID_SOCKET) {
		connection = inet_connect(hostname, port, state);
		if (proxy && proxy->socks5()) {
			socks5_connect(state, connection.get(), *proxy, request.url().host(), get_port(&request.url()));
		}
	}
	std::string req = make_http_request(request, postdata, proxy, false);

	state.remaining_ms();
	state.enter(Stage::Send);
	send_all(state, connection.get(), nullptr, req.data(), req.size());
	if (postdata && !postdata->data.empty()) {
		send_all(state, connection.get(), nullptr, postdata->data.data(), postdata->data.size());
	}
	state.enter(Stage::Receive);
	receive_(opt, [&](char *ptr, int len) {
		return socket_io(state, connection.get(), POLLIN, [&] { return recv(connection.get(), ptr, len, 0); });
	});
	if (m->keep_alive) m->sock = std::move(connection);
	return true;
}

bool WebClient::https_getpost(InetClient::Request const &request_req, InetClient::Post const *postdata, WebRequestState &state)
{
	auto const &opt = state.options;
#if USE_OPENSSL

	auto *sslctx = m->webcx->m->ctx;
	if (!sslctx) throw InetClient::Error("TLS context unavailable", InetClient::Error::SSL);

	InetClient::Request server_req;

	WebProxy const *proxy = m->webcx->https_proxy();
	if (proxy) {
		server_req = InetClient::Request(proxy->server);
	} else {
		server_req = request_req;
	}

	std::string hostname = server_req.url().host();
	int port = get_port(&server_req.url());
	std::string const &tls_host = request_req.url().host();
	if (tls_host.empty()) throw InetClient::Error("Missing TLS server hostname", InetClient::Error::Security);
	int tls_port = get_port(&request_req.url());
	bool strict = m->webcx->m->strict_certificate_verification;

	Socket connection = std::move(m->sock);
	auto session = std::move(m->ssl);
	if (!session) {
		connection = inet_connect(hostname, port, state);
		const auto sock = connection.get();
		if (proxy && proxy->socks5()) {
			socks5_connect(state, sock, *proxy, tls_host, tls_port);
		} else if (proxy) {
			state.enter(Stage::Proxy);
			connect_tunnel(state, sock, *proxy, http_host(tls_host) + ":" + std::to_string(tls_port));
		}

		state.enter(Stage::Handshake);
		session.reset(SSL_new(sslctx));
		auto *ssl = session.get();
		if (!ssl) throw InetClient::Error("TLS allocation failed", InetClient::Error::SSL);
		SSL_set_verify(ssl, strict ? SSL_VERIFY_PEER : SSL_VERIFY_NONE, nullptr);
		SSL_set_hostflags(ssl, X509_CHECK_FLAG_NO_PARTIAL_WILDCARDS);
		if (!SSL_set1_host(ssl, tls_host.c_str()) || !SSL_set_tlsext_host_name(ssl, tls_host.c_str())
		        || SSL_set_fd(ssl, (int)sock) != 1) {
			throw InetClient::Error("TLS setup failed", InetClient::Error::SSL);
		}
		tls_io(state, sock, ssl, [&] { return SSL_connect(ssl); });
		if (strict && SSL_get_verify_result(ssl) != X509_V_OK) {
			throw InetClient::Error("Certificate verification failed", InetClient::Error::Security);
		}
		X509 *peer = SSL_get_peer_certificate(ssl);
		if (!peer) throw InetClient::Error("Missing server certificate", InetClient::Error::Security);
		X509_free(peer);
	}

	std::string request = make_http_request(request_req, postdata, proxy, true);

	state.remaining_ms();
	state.enter(Stage::Send);
	send_all(state, connection.get(), session.get(), request.data(), request.size());
	if (postdata) send_all(state, connection.get(), session.get(), postdata->data.data(), postdata->data.size());

	state.enter(Stage::Receive);
	receive_(opt, [&](char *ptr, int len) {
		return tls_io(state, connection.get(), session.get(), [&] { return SSL_read(session.get(), ptr, len); });
	});
	if (m->keep_alive) {
		m->sock = std::move(connection);
		m->ssl = std::move(session);
	} else {
		// One nonblocking close_notify attempt. Never wait for the peer to reply.
		SSL_shutdown(session.get());
	}
	return true;
#endif
	return false;
}

bool WebClient::getpost(InetClient::Request const &req, InetClient::Post const *postdata, InetClient::Response *out, RequestOption const &opt)
{
	reset();
	WebRequestState state(opt);
	bool ok = false;
	try {
		if (!m->webcx->m) {
			throw InetClient::Error("WebContext is null.");
		}
		m->webcx->m->broken_pipe = false;
		state.remaining_ms();
#ifdef __linux__
		BlockSigPipe block_sigpipe;
#endif
		const bool tls = req.url().is_ssl();
		const auto *proxy = tls ? m->webcx->https_proxy() : m->webcx->http_proxy();
		set_default_header(req, postdata, opt);
		std::optional<Private::ConnectionKey> key;
		if (opt.keep_alive) {
			auto const &path = req.url().path();
			const auto query = path.find('?');
			key = Private::ConnectionKey{
				req.url().host(), get_port(&req.url()), tls, m->http_version,
				proxy ? *proxy : WebProxy{}, tls && m->webcx->is_strict_certificate_verification(),
				tls ? m->webcx->m->trust_revision : 0, req.headers(),
				query == path.npos ? std::string{} : path.substr(query)
			};
			const auto auth = req.auth();
			if (auth.type == InetClient::Authorization::Basic) {
				key->headers.push_back("Authorization: Basic " + base64_encode(auth.uid + ":" + auth.pwd));
			}
			for (auto const &header : m->request_header) {
				if (x_strnicmp(header.c_str(), "Connection:", 11) == 0 &&
				        has_connection_token(std::string_view(header).substr(11), "close")) {
					key.reset();
					break;
				}
			}
		}

		// A readable idle socket indicates EOF, unsolicited bytes or a TLS alert.
		// Reconnect only before sending. Never replay a request after an I/O error.
		if (key && key == m->idle && m->sock.get() != INVALID_SOCKET) {
			PollFd fd{m->sock.get(), POLLIN, 0};
			if ((m->ssl && SSL_pending(m->ssl.get())) || state.poll_once(&fd, 1, 0)) close();
		} else {
			close();
		}
		m->idle.reset();
		m->keep_alive = key.has_value();
		bool received = tls
			? https_getpost(req, postdata, state)
			: http_getpost(req, postdata, state);
		if (!received || m->webcx->m->broken_pipe) throw InetClient::Error("Transfer failed", InetClient::Error::Network);
		state.remaining_ms();
		if (m->keep_alive) m->idle = std::move(key);
		ok = true;
	} catch (InetClient::Error const &e) {
		m->error = InetClient::Error(e.what(), e.code(), state.stage);
		close();
	}
	m->request_header.clear();
	if (!ok) {
		*out = {};
	}
	return ok;
}

int WebClient::get(const InetClient::Request &req, RequestOption const &opt)
{
	if (getpost(req, nullptr, &m->response, opt)) {
		return m->response.code;
	}
	return -1;
}

int WebClient::post(const InetClient::Request &req, const InetClient::Post *postdata, RequestOption const &opt)
{
	if (getpost(req, postdata, &m->response, opt)) {
		return m->response.code;
	}
	return -1;
}

int WebClient::get(const InetClient::Request &req)
{
	RequestOption opt;
	opt.keep_alive = m->webcx->m->use_keep_alive;
	return get(req, opt);
}

int WebClient::post(const InetClient::Request &req, const InetClient::Post *postdata)
{
	RequestOption opt;
	opt.keep_alive = m->webcx->m->use_keep_alive;
	return post(req, postdata, opt);
}

std::string WebClient::header_value(std::vector<std::string> const *header, std::string const &name)
{
	for (size_t i = 1; i < header->size(); i++) {
		std::string const &line = header->at(i);
		char const *begin = line.c_str();
		char const *end = begin + line.size();
		char const *colon = strchr(begin, ':');
		if (colon) {
			if (size_t(colon - begin) == name.size() && x_strnicmp(begin, name.c_str(), name.size()) == 0) {
				char const *ptr = colon + 1;
				while (ptr < end && isspace(*ptr & 0xff)) ptr++;
				return std::string(ptr, end);
			}
		}
	}
	return std::string();
}

std::string WebClient::header_value(std::string const &name) const
{
	return header_value(&m->response.header, name);
}

std::string WebClient::content_type() const
{
	std::string s = header_value("Content-Type");
	char const *begin = s.c_str();
	char const *end = begin + s.size();
	char const *ptr = begin;
	while (ptr < end) {
		int c = *ptr & 0xff;
		if (c == ';' || c < 0x21) break;
		ptr++;
	}
	if (ptr < end) return std::string(begin, ptr);
	return s;
}

size_t WebClient::content_length() const
{
	return m->response.content.size();
}

char const *WebClient::content_data() const
{
	if (m->response.content.empty()) return "";
	return &m->response.content[0];
}

void WebClient::close()
{
	m->ssl.reset();
	m->sock = Socket();

	m->idle.reset();
	m->keep_alive = false;
}

void WebClient::add_header(std::string const &text)
{
	if (header_contains_newline(text)) {
		throw InetClient::Error("Invalid header: contains newline characters", InetClient::Error::Security);
	}
	m->request_header.push_back(text);
}

InetClient::Response const &WebClient::response() const
{
	return m->response;
}

void WebClient::make_application_www_form_urlencoded(char const *begin, char const *end, InetClient::Post *out)
{
	*out = InetClient::Post();
	out->content_type = ContentType::APPLICATION_X_WWW_FORM_URLENCODED;
	vappend(&out->data, begin, end - begin);
}

void WebClient::make_multipart_form_data(std::vector<Part> const &parts, InetClient::Post *out, std::string const &boundary)
{
	*out = InetClient::Post();
	out->content_type = ContentType::MULTIPART_FORM_DATA;
	out->boundary = boundary;

	for (Part const &part : parts) {
		vappend(&out->data, "--");
		vappend(&out->data, out->boundary);
		vappend(&out->data, "\r\n");
		if (!part.content_disposition.type.empty()) {
			ContentDisposition const &cd = part.content_disposition;
			std::string s;
			s = "Content-Disposition: ";
			s += cd.type;
			auto Add = [&s](std::string const &name, std::string const &value){
				if (!value.empty()) {
					s += "; " + name + "=\"";
					s += value;
					s += '\"';
				}
			};
			Add("name", cd.name);
			Add("filename", cd.filename);
			vappend(&out->data, s);
			vappend(&out->data, "\r\n");
		}
		if (!part.content_type.empty()) {
			vappend(&out->data, "Content-Type: " + part.content_type + "\r\n");
		}
		if (!part.content_transfer_encoding.empty()) {
			vappend(&out->data, "Content-Transfer-Encoding: " + part.content_transfer_encoding + "\r\n");
		}
		vappend(&out->data, "\r\n");
		vappend(&out->data, part.data, part.size);
		vappend(&out->data, "\r\n");
	}

	vappend(&out->data, "--");
	vappend(&out->data, out->boundary);
	vappend(&out->data, "--\r\n");
}

void WebClient::make_multipart_form_data(char const *data, size_t size, InetClient::Post *out, std::string const &boundary)
{
	Part part;
	part.data = data;
	part.size = size;
	std::vector<Part> parts;
	parts.push_back(part);
	make_multipart_form_data(parts, out, boundary);
}


//

WebContext::WebContext()
	: m(new Private)
{
	// set_http_version(httpver);
#if USE_OPENSSL
	SSL_load_error_strings();
	SSL_library_init();
	m->ctx = SSL_CTX_new(TLS_client_method());
	if (!m->ctx) return;
	SSL_CTX_set_default_verify_paths(m->ctx);
	SSL_CTX_set_min_proto_version(m->ctx, TLS1_2_VERSION);
#ifdef _WIN32
	SSL_CTX_set_cert_verify_callback(m->ctx, verify_server_certificate, nullptr);
#endif
#endif
}

WebContext::~WebContext()
{
#if USE_OPENSSL
	SSL_CTX_free(m->ctx);
#endif
	delete m;
}

void WebContext::set_http_version(WebClient::HttpVersion httpver)
{
	m->http_version = httpver;
}

void WebContext::set_keep_alive_enabled(bool f)
{
	m->use_keep_alive = f;
}

void WebContext::set_proxy(WebProxy const &proxy)
{
	m->http_proxy = m->https_proxy = proxy;
	m->allow_http_proxy_fallback = false;
}

// The legacy string setters also accept SOCKS5 URLs with escaped user info.
// Keep credentials separate from the server address used for DNS and routing.
static WebProxy proxy_from_url(std::string const &server)
{
	WebProxy proxy{server, {}, {}};
	if (!proxy.socks5()) return proxy;
	constexpr size_t start = std::string_view("socks5://").size();
	const auto at = server.find('@', start);
	if (at == server.npos) return proxy;
	auto decode = [](std::string_view value) {
		std::string result;
		for (size_t i = 0; i < value.size(); ++i) {
			if (value[i] != '%') {
				result += value[i];
				continue;
			}
			if (value.size() - i < 3) return std::string{};
			unsigned byte = 0;
			const auto end = value.data() + i + 3;
			if (std::from_chars(end - 2, end, byte, 16).ptr != end) return std::string{};
			result += static_cast<char>(byte);
			i += 2;
		}
		return result;
	};
	const auto info = std::string_view(server).substr(start, at - start);
	auto sep = info.find(':');
	if (sep != info.npos && info.find_first_of("/?#") == info.npos) {
		proxy.user = decode(info.substr(0, sep));
		proxy.password = decode(info.substr(sep + 1));
	}
	if (proxy.user.empty() || proxy.password.empty()) {
		// Invalid settings must not fall back to anonymous or direct access.
		return {"socks5://", {}, {}};
	}
	proxy.server.erase(start, at + 1 - start);
	return proxy;
}

void WebContext::set_http_proxy(std::string const &proxy)
{
	m->http_proxy = proxy_from_url(proxy);
}

void WebContext::set_https_proxy(std::string const &proxy, bool allow_http_fallback)
{
	m->https_proxy = proxy_from_url(proxy);
	m->allow_http_proxy_fallback = allow_http_fallback;
}

const WebProxy *WebContext::http_proxy() const
{
	if (!m->http_proxy.empty()) {
		return &m->http_proxy;
	}
	return nullptr;
}

const WebProxy *WebContext::https_proxy() const
{
	if (!m->https_proxy.empty()) {
		return &m->https_proxy;
	}
	if (m->allow_http_proxy_fallback && !m->http_proxy.empty()) {
		return &m->http_proxy;
	}
	return nullptr;
}

bool WebContext::load_cacert(char const *path)
{
#if USE_OPENSSL
	++m->trust_revision;
	return m->ctx && SSL_CTX_load_verify_locations(m->ctx, path, nullptr) == 1;
#else
	return false;
#endif
}

void WebContext::set_strict_certificate_verification(bool strict)
{
	m->strict_certificate_verification = strict;
}

bool WebContext::is_strict_certificate_verification() const
{
	return m->strict_certificate_verification;
}

void WebContext::notify_broken_pipe()
{
	m->broken_pipe = true;
}

std::string WebClient::quick_get(std::string const &url)
{
	WebContext wc;
	wc.set_http_version(WebClient::HTTP_1_1);
	wc.set_keep_alive_enabled(false);
	WebClient http(&wc);
	if (http.get(InetClient::Request(url)) / 100 == 2) {
		return {http.content_data(), http.content_length()};
	}
	return http.error().what();
}

std::string WebClient::checkip()
{
	auto s = quick_get("http://checkip.amazonaws.com/");
	return (std::string)trimmed(s);
}

#ifdef NDEBUG
#define ASSERT_REPORT(msg) do { fprintf(stderr, "%s\n", msg); std::abort(); } while (0)
#else
#define ASSERT_REPORT(msg) assert(false && (msg))
#endif

#define ASSERT_EQ(a, b) do { auto const &_a = (a); auto const &_b = (b); if (!(_a == _b)) ASSERT_REPORT("ASSERT_EQ failed: " #a " == " #b); } while (0)
#define ASSERT_NE(a, b) do { auto const &_a = (a); auto const &_b = (b); if (_a == _b) ASSERT_REPORT("ASSERT_NE failed: " #a " != " #b); } while (0)
#define ASSERT_TRUE(a) do { bool _v = (a); if (!_v) ASSERT_REPORT("ASSERT_TRUE failed: " #a); } while (0)
#define ASSERT_FALSE(a) do { bool _v = (a); if (_v) ASSERT_REPORT("ASSERT_FALSE failed: " #a); } while (0)

void WebClient::self_test()
{
	auto decode_chunked = [](char const *begin, char const *end, std::vector<char> *out) {
		RequestOption options;
		ResponseReader reader([&](char *buffer, int size) {
			int n = std::min<int>(end - begin, size);
			std::memcpy(buffer, begin, n);
			begin += n;
			return n;
		}, *out, options);
		try {
			reader.read_chunks();
			reader.finish();
			return true;
		} catch (InetClient::Error const &) {
			return false;
		}
	};
	auto test_decode = [&](char const *input)->std::string {
		std::vector<char> out;
		ASSERT_TRUE(decode_chunked(input, input + strlen(input), &out));
		return std::string(out.begin(), out.end());
	};

	// decode_chunked 正常系
	ASSERT_EQ(test_decode("5\r\nhello\r\n0\r\n\r\n"), "hello");
	ASSERT_EQ(test_decode("5\r\nhello\r\n5\r\nworld\r\n0\r\n\r\n"), "helloworld");
	ASSERT_EQ(test_decode("5;ext=value\r\nhello\r\n0\r\n\r\n"), "hello");
	ASSERT_EQ(test_decode("5\r\nhello\r\n0\r\nTrailer: value\r\n\r\n"), "hello");
	ASSERT_EQ(test_decode("0\r\n\r\n"), "");
	ASSERT_EQ(test_decode("A\r\n0123456789\r\n0\r\n\r\n"), "0123456789");
	ASSERT_EQ(test_decode("a\r\n0123456789\r\n0\r\n\r\n"), "0123456789");

	// decode_chunked 異常系
	{
		std::vector<char> out;
		std::string bad = "5\r\nhi\r\n0\r\n\r\n";
		ASSERT_FALSE(decode_chunked(bad.data(), bad.data() + bad.size(), &out));
	}
	{
		std::vector<char> out;
		std::string bad = "5\r\nhello\r\n";
		ASSERT_FALSE(decode_chunked(bad.data(), bad.data() + bad.size(), &out));
	}
	{
		std::vector<char> out;
		std::string bad = "zz\r\n\r\n";
		ASSERT_FALSE(decode_chunked(bad.data(), bad.data() + bad.size(), &out));
	}
	{
		std::vector<char> out;
		std::string bad = "5\r\nhello\r\n0\r\nTrailer\r\n";
		ASSERT_FALSE(decode_chunked(bad.data(), bad.data() + bad.size(), &out));
	}

	// ヘッダー改行検証
	{
		bool caught = false;
		try {
			InetClient::Request req("http://example.com/");
			req.add_header("X-Evil: value\r\nX-Injected: evil");
		} catch (InetClient::Error const &) {
			caught = true;
		}
		ASSERT_TRUE(caught);
	}
	{
		bool caught = false;
		try {
			WebContext wc;
			wc.set_http_version(WebClient::HTTP_1_1);
			WebClient http(&wc);
			http.add_header("X-Evil: value\r\nX-Injected: evil");
		} catch (InetClient::Error const &) {
			caught = true;
		}
		ASSERT_TRUE(caught);
	}
}

