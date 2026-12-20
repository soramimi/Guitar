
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

#include <set>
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
};

thread_local bool WebContext::Private::broken_pipe = false;

struct WebClient::Private {
	std::vector<std::string> request_header;
	InetClient::Error error;
	InetClient::Response response;
	WebContext *webcx;
	WebClient::HttpVersion http_version = WebClient::HTTP_1_0;
	int crlf_state = 0;
	size_t content_offset = 0;
	std::string last_host_name;
	int last_port = 0;
	std::string last_tls_host;
	int last_tls_port = 0;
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
	m->crlf_state = 0;
	m->content_offset = 0;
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
	const auto &target = proxy && !https ? url.url().full_request() : url.url().path();
	str.append(target, 0, target.find('#'));
	str += m->http_version == HTTP_1_1 ? " HTTP/1.1\r\n" : " HTTP/1.0\r\n";

	if (proxy && !https) str += proxy_authorization(*proxy);
	for (std::string const &s: m->request_header) {
		str += s;
		str += "\r\n";
	}

	str += "\r\n";
	return str;
}

void WebClient::parse_http_header(char const *begin, char const *end, std::vector<std::string> *header)
{
	if (begin < end) {
		char const *left = begin;
		char const *right = left;
		while (1) {
			if (right >= end) {
				break;
			}
			if (*right == '\r' || *right == '\n') {
				if (left < right) {
					header->push_back(std::string(left, right));
				}
				if (right + 1 < end && *right == '\r' && right[1] == '\n') {
					right++;
				}
				right++;
				if (*right == '\r' || *right == '\n') {
					if (right + 1 < end && *right == '\r' && right[1] == '\n') {
						right++;
					}
					right++;
					break;
				}
				left = right;
			} else {
				right++;
			}
		}
	}
}

void WebClient::parse_http_header(char const *begin, char const *end, InetClient::Response *out)
{
	*out = {};
	parse_http_header(begin, end, &out->header);
	parse_header(&out->header, out);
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

} // namespace

void WebClient::on_end_header(std::vector<char> const *vec, WebClientHandler *handler)
{
	if (vec->empty()) return;
	char const *begin = &vec->at(0);
	char const *end = begin + vec->size();
	parse_http_header(begin, end, &m->response);
	if (m->response.code == 407) throw InetClient::Error("Proxy authentication required", InetClient::Error::ProxyAuthenticationRequired);
	if (handler) {
		handler->checkHeader(this);
	}
}

void WebClient::append(char const *ptr, size_t len, std::vector<char> *out, WebClientHandler *handler)
{
	size_t offset = out->size();
	out->insert(out->end(), ptr, ptr + len);

	if (m->crlf_state < 0) {
		// nop
	} else {
		for (size_t i = 0; i < len; i++) {
			int c = (unsigned char)ptr[i];
			if (c == '\r') {
				m->crlf_state |= 1;
			} else if (c == '\n') {
				m->crlf_state |= 1;
				m->crlf_state++;
			} else {
				m->crlf_state = 0;
			}
			if (m->crlf_state == 4) {
				m->content_offset = offset + i + 1;
				on_end_header(out, handler);
				m->crlf_state = -1;
				break;
			}
		}
	}
	if (handler && m->content_offset > 0) {
		offset = out->size();
		if (offset > m->content_offset) {
			size_t len = offset - m->content_offset;
			char const *ptr = &out->at(m->content_offset);
			handler->checkContent(ptr, len);
		}
	}
}

static char *stristr(char *str1, char const *str2)
{
	if (!str1 || !str2) return nullptr;
	
	size_t len1 = strlen(str1);
	size_t len2 = strlen(str2);
	
	if (len2 == 0) return str1; // Empty search string
	if (len2 > len1) return nullptr; // Search string longer than target
	
	for (size_t i = 0; i + len2 <= len1; i++) {
		if (x_strnicmp(str1 + i, str2, len2) == 0) {
			return str1 + i;
		}
	}
	return nullptr;
}

class ResponseHeader {
public:
	size_t pos = 0;
	std::vector<char> line;
	int content_length = -1;
	bool connection_keep_alive = false;
	bool connection_close = false;
	struct {
		bool chunked = false;
	} internal;
	int lf = 0;
	enum State {
		Header,
		Content,
	};
	State state = Header;
	void put(int c)
	{
		pos++;
		if (state == Header) {
			if (c== '\r' || c == '\n') {
				if (!line.empty()) {
					line.push_back(0);
					char *begin = &line[0];
					char *p = strchr(begin, ':');
					if (p && *p == ':') {
						*p++ = 0;
						auto IS = [&](char const *name){ return x_stricmp(begin, name) == 0; };
						if (IS("content-length")) {
							content_length = strtol(p, nullptr, 10);
						} else if (IS("connection")) {
							if (stristr(p, "keep-alive")) {
								connection_keep_alive = true;
							} else if (stristr(p, "close")) {
								connection_close = true;
							}
						} else if (IS("transfer-encoding")) {
							std::vector<std::string> vec;
							auto SPLIT = [](char const *str, char sep, std::vector<std::string> *out){
								out->clear();
								char const *begin = str;
								char const *end = begin + strlen(str);
								char const *ptr = begin;
								char const *left = ptr;
								while (1) {
									char c = 0;
									if (ptr < end) {
										c = *ptr;
									}
									if (c == sep || c == 0) {
										if (left < ptr) {
											char const *l = left;
											char const *r = ptr;
											while (l < r && isspace((unsigned char)*l)) l++;
											while (l < r && isspace((unsigned char)r[-1])) r--;
											out->emplace_back(l, r);
										}
										if (c == 0) break;
										ptr++;
										left = ptr;
									} else {
										ptr++;
									}
								}
							};
							SPLIT(p, ',', &vec);
							auto it = std::find(vec.begin(), vec.end(), "chunked");
							internal.chunked = it != vec.end();
						}
					}
					line.clear();
				}
				if (c== '\r') {
					return;
				}
				if (c == '\n') {
					lf++;
					if (lf == 2) {
						state = Content;
					}
					return;
				}
			}
			lf = 0;
			line.push_back(c);
		}
	}
};

void WebClient::receive_(RequestOption const &opt, std::function<int(char *, int)> const &rcv, ResponseHeader *rh, std::vector<char> *out)
{
	char buf[4096];
	size_t pos = 0;
	enum ChunkState {
		NO_CHUNK,
		CHUNK_HEADER,
		CHUNK_EXTENSION,
		CHUNK_DATA,
		CHUNK_END,
		CHUNK_TRAILER,
	};

	int chunk_state = NO_CHUNK;
	size_t chunked_offset = 0;
	size_t chunked_length = 0;
	size_t decoded_size = 0;
	size_t line_length = 0; // chunk size/extension 行の長さ
	size_t trailer_line_length = 0; // trailer 行の長さ
	while (1) {
		int n;
		if (rh->state == ResponseHeader::Content && chunk_state != NO_CHUNK) {
			while (chunked_offset < out->size()) {
				int c = (unsigned char)(*out)[chunked_offset++];
				if (chunk_state == CHUNK_HEADER) {
					if (c == '\n') {
						line_length = 0;
						if (chunked_length == 0) {
							chunk_state = CHUNK_TRAILER;
							continue;
						}
						chunk_state = CHUNK_DATA;
						continue;
					}
					if (c == '\r') continue;
					if (c == ';') {
						chunk_state = CHUNK_EXTENSION;
						continue;
					}
					if (!isxdigit(c)) {
						throw InetClient::Error("Invalid chunked encoding: unexpected character in chunk size");
					}
					if (++line_length > MAX_CHUNK_LINE_LENGTH) {
						throw InetClient::Error("Invalid chunked encoding: chunk size line too long");
					}
					// 16進変換（ロケール非依存）
					size_t digit;
					if (c >= '0' && c <= '9') {
						digit = c - '0';
					} else if (c >= 'a' && c <= 'f') {
						digit = c - 'a' + 10;
					} else {
						digit = c - 'A' + 10;
					}
					// オーバーフロー防止
					if (chunked_length > (std::numeric_limits<size_t>::max() - digit) / 16) {
						throw InetClient::Error("Invalid chunked encoding: chunk size overflow");
					}
					chunked_length = chunked_length * 16 + digit;
					if (chunked_length > MAX_CHUNK_HEADER_VALUE) {
						throw InetClient::Error("Invalid chunked encoding: chunk size exceeds limit");
					}
				} else if (chunk_state == CHUNK_EXTENSION) {
					if (c == '\n') {
						line_length = 0;
						if (chunked_length == 0) {
							chunk_state = CHUNK_TRAILER;
							continue;
						}
						chunk_state = CHUNK_DATA;
						continue;
					}
					if (c == '\r') continue;
					if (++line_length > MAX_CHUNK_LINE_LENGTH) {
						throw InetClient::Error("Invalid chunked encoding: chunk extension line too long");
					}
				} else if (chunk_state == CHUNK_DATA) {
					if (opt.max_response_size && decoded_size >= opt.max_response_size) {
						throw InetClient::Error("Response too large", InetClient::Error::ResponseTooLarge);
					}
					++decoded_size;
					if (--chunked_length == 0) chunk_state = CHUNK_END;
				} else if (chunk_state == CHUNK_END) {
					if (c == '\n') {
						chunk_state = CHUNK_HEADER;
						chunked_length = 0;
						continue;
					}
					if (c == '\r') {
						continue;
					}
					throw InetClient::Error("Invalid chunked encoding: expected CRLF after chunk data");
				} else if (chunk_state == CHUNK_TRAILER) {
					if (c == '\n') {
						if (trailer_line_length == 0) return;
						trailer_line_length = 0;
						continue;
					}
					if (c == '\r') continue;
					if (++trailer_line_length > MAX_CHUNK_LINE_LENGTH) {
						throw InetClient::Error("Invalid chunked encoding: trailer line too long");
					}
				}
			}
			n = (int)sizeof(buf);
		} else if (rh->state == ResponseHeader::Content && rh->content_length >= 0) {
			size_t received = pos - rh->pos;
			if (received >= (size_t)rh->content_length) break;
			n = (int)std::min(sizeof(buf), (size_t)rh->content_length - received);
		} else {
			n = (int)sizeof(buf);
		}
		if (opt.max_response_size && rh->state == ResponseHeader::Content && !rh->internal.chunked &&
		        (pos - rh->pos > opt.max_response_size || (rh->content_length >= 0 && (size_t)rh->content_length > opt.max_response_size))) {
			throw InetClient::Error("Response too large", InetClient::Error::ResponseTooLarge);
		}
		n = rcv(buf, n);
		if (n < 0) throw InetClient::Error("Receive failed", InetClient::Error::Network);
		if (n == 0) {
			m->keep_alive = false;
			if (rh->state != ResponseHeader::Content || (rh->content_length >= 0 && !rh->internal.chunked)) {
				throw InetClient::Error("Incomplete HTTP response", InetClient::Error::Protocol);
			}
			if (chunk_state != NO_CHUNK) {
				throw InetClient::Error("Invalid chunked encoding: connection closed before end of chunks");
			}
			break;
		}
		append(buf, n, out, opt.handler);
		pos += n;
		if (rh->state == ResponseHeader::Header) {
			for (int i = 0; i < n; i++) {
				rh->put(buf[i]);
				if (rh->state == ResponseHeader::Content) {
					m->keep_alive = opt.keep_alive && rh->connection_keep_alive && !rh->connection_close;
					if (m->response.code == 204 || m->response.code == 304) return;
					if (rh->internal.chunked) {
						chunk_state = CHUNK_HEADER;
						chunked_offset = rh->pos;
					}
					break;
				}
			}
		}
	}
}

namespace {

using Error = InetClient::Error;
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

bool WebClient::http_getpost(InetClient::Request const &request, InetClient::Post const *postdata, WebRequestState &state, ResponseHeader *rh, std::vector<char> *out)
{
	auto const &opt = state.options;
	clear_error();
	out->clear();

	InetClient::Request server_req;

	WebProxy const *proxy = m->webcx->http_proxy();
	if (proxy) {
		server_req = InetClient::Request(proxy->server);
	} else {
		server_req = request;
	}

	std::string hostname = server_req.url().host();
	int port = get_port(&server_req.url());

	m->keep_alive = opt.keep_alive && !m->ssl && hostname == m->last_host_name && port == m->last_port;
	if (!m->keep_alive) close();

	Socket connection = std::move(m->sock);
	if (connection.get() == INVALID_SOCKET) {
		connection = inet_connect(hostname, port, state);
	}
	m->last_host_name = hostname;
	m->last_port = port;

	set_default_header(request, postdata, opt);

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
	}, rh, out);
	if (m->keep_alive) m->sock = std::move(connection);
	return true;
}

bool WebClient::https_getpost(InetClient::Request const &request_req, InetClient::Post const *postdata, WebRequestState &state, ResponseHeader *rh, std::vector<char> *out)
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

	m->keep_alive = opt.keep_alive && m->ssl && hostname == m->last_host_name && port == m->last_port
			&& tls_host == m->last_tls_host && tls_port == m->last_tls_port
			&& (!strict || (SSL_get_verify_mode(m->ssl.get()) & SSL_VERIFY_PEER));
	if (!m->keep_alive) close();

	Socket connection = std::move(m->sock);
	auto session = std::move(m->ssl);
	if (!session) {
		connection = inet_connect(hostname, port, state);
		const auto sock = connection.get();
		if (proxy) {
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

	// Update connection state
	m->last_host_name = hostname;
	m->last_port = port;
	m->last_tls_host = tls_host;
	m->last_tls_port = tls_port;

	// Prepare request
	set_default_header(request_req, postdata, opt);
	std::string request = make_http_request(request_req, postdata, proxy, true);

	state.remaining_ms();
	state.enter(Stage::Send);
	send_all(state, connection.get(), session.get(), request.data(), request.size());
	if (postdata) send_all(state, connection.get(), session.get(), postdata->data.data(), postdata->data.size());

	state.enter(Stage::Receive);
	receive_(opt, [&](char *ptr, int len) {
		return tls_io(state, connection.get(), session.get(), [&] { return SSL_read(session.get(), ptr, len); });
	}, rh, out);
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

bool decode_chunked(char const *begin, char const *end, std::vector<char> *out)
{
	if (!out) return false;
	out->clear();
	if (!begin || begin > end) return false;
	if (begin == end) return true;

	char const *ptr = begin;
	size_t total_size = 0;

	auto parse_hex_digit = [](int c)->size_t {
		if (c >= '0' && c <= '9') return c - '0';
		if (c >= 'a' && c <= 'f') return c - 'a' + 10;
		return c - 'A' + 10;
	};

	while (ptr < end) {
		// chunk size 行の終わりを探す
		char const *line_end = ptr;
		while (line_end < end && *line_end != '\n') {
			line_end++;
		}
		if (line_end >= end) {
			fprintf(stderr, "decode_chunked: truncated chunk size line\n");
			return false;
		}

		size_t line_len = static_cast<size_t>(line_end - ptr);
		if (line_len > MAX_CHUNK_LINE_LENGTH) {
			fprintf(stderr, "decode_chunked: chunk size line too long\n");
			return false;
		}

		// chunk size をパース（';' または '\r' まで）
		char const *p = ptr;
		size_t chunk_size = 0;
		while (p < line_end && *p != ';' && *p != '\r') {
			int c = (unsigned char)*p;
			if (!isxdigit(c)) {
				fprintf(stderr, "decode_chunked: invalid character in chunk size\n");
				return false;
			}
			size_t digit = parse_hex_digit(c);
			if (chunk_size > (std::numeric_limits<size_t>::max() - digit) / 16) {
				fprintf(stderr, "decode_chunked: chunk size overflow\n");
				return false;
			}
			chunk_size = chunk_size * 16 + digit;
			if (chunk_size > MAX_CHUNK_HEADER_VALUE) {
				fprintf(stderr, "decode_chunked: chunk size exceeds limit\n");
				return false;
			}
			p++;
		}

		// chunk-extension は line_end までスキップ（既に line_len で制限済み）
		ptr = line_end + 1;

		if (chunk_size == 0) {
			// 終端チャンク。trailer ヘッダーを空行までスキップ
			while (ptr < end) {
				char const *trailer_end = ptr;
				while (trailer_end < end && *trailer_end != '\n') {
					trailer_end++;
				}
				if (trailer_end >= end) {
					fprintf(stderr, "decode_chunked: truncated trailer\n");
					return false;
				}
				size_t trailer_line_len = static_cast<size_t>(trailer_end - ptr);
				if (trailer_line_len > MAX_CHUNK_LINE_LENGTH) {
					fprintf(stderr, "decode_chunked: trailer line too long\n");
					return false;
				}
				// 空行判定（"\r\n" または "\n"）
				if (trailer_line_len == 0 || (trailer_line_len == 1 && *ptr == '\r')) {
					return true;
				}
				ptr = trailer_end + 1;
			}
			fprintf(stderr, "decode_chunked: truncated trailer terminator\n");
			return false;
		}

		// chunk データ + 終端 CRLF が収まるか
		size_t remaining = static_cast<size_t>(end - ptr);
		if (remaining < chunk_size + 2) {
			fprintf(stderr, "decode_chunked: truncated chunk data\n");
			return false;
		}
		if (ptr[chunk_size] != '\r' || ptr[chunk_size + 1] != '\n') {
			fprintf(stderr, "decode_chunked: missing CRLF after chunk data\n");
			return false;
		}

		// 総サイズ上限
		if (total_size > MAX_CHUNK_TOTAL_SIZE - chunk_size) {
			fprintf(stderr, "decode_chunked: total size exceeds limit\n");
			return false;
		}
		total_size += chunk_size;

		out->insert(out->end(), ptr, ptr + chunk_size);
		ptr += chunk_size + 2;
	}

	fprintf(stderr, "decode_chunked: unexpected end of chunked data\n");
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
		ResponseHeader rh;
		std::vector<char> res;
		bool received = req.url().is_ssl()
			? https_getpost(req, postdata, state, &rh, &res)
			: http_getpost(req, postdata, state, &rh, &res);
		if (!received || m->webcx->m->broken_pipe) throw InetClient::Error("Transfer failed", InetClient::Error::Network);
		if (out->code < 100 || out->code > 599) throw InetClient::Error("Invalid HTTP status", InetClient::Error::Protocol);
		if (!res.empty()) {
			char const *begin = &res[0];
			char const *end = begin + res.size();
			char const *ptr = begin + m->content_offset;
			if (ptr < end) {
				if (rh.internal.chunked) {
					if (!decode_chunked(ptr, end, &out->content)) {
						throw InetClient::Error("Invalid chunked response", InetClient::Error::Protocol);
					}
				} else {
					out->content.assign(ptr, end);
				}
			}
		}
		if (opt.max_response_size && out->content.size() > opt.max_response_size) {
			throw InetClient::Error("Response too large", InetClient::Error::ResponseTooLarge);
		}
		state.remaining_ms();
		ok = true;
	} catch (InetClient::Error const &e) {
		m->error = InetClient::Error(e.what(), e.code(), state.stage);
		close();
	}
	if (!ok) {
		*out = {};
	}
	return ok;
}

void WebClient::parse_header(std::vector<std::string> const *header, InetClient::Response *res)
{
	if (0) { // for debug
		for (std::string const &s : *header) {
			fprintf(stderr, "%s\n", s.c_str());
		}
	}
	if (!header->empty()) {
		std::string const &line = header->at(0);
		char const *begin = line.c_str();
		char const *end = begin + line.size();
		if (line.size() > 5 && strncmp(line.c_str(), "HTTP/", 5) == 0) {
			int state = 0;
			res->version.hi = res->version.lo = res->code = 0;
			char const *ptr = begin + 5;
			while (1) {
				int c = 0;
				if (ptr < end) {
					c = (unsigned char)*ptr;
				}
				switch (state) {
				case 0:
					if (isdigit(c)) {
						res->version.hi = res->version.hi * 10 + (c - '0');
					} else if (c == '.') {
						state = 1;
					} else {
						state = -1;
					}
					break;
				case 1:
					if (isdigit(c)) {
						res->version.lo = res->version.lo * 10 + (c - '0');
					} else if (isspace(c)) {
						state = 2;
					} else {
						state = -1;
					}
					break;
				case 2:
					if (isspace(c)) {
						if (res->code != 0) {
							state = -1;
						}
					} else if (isdigit(c)) {
						res->code = res->code * 10 + (c - '0');
					} else {
						state = -1;
					}
					break;
				default:
					state = -1;
					break;
				}
				if (c == 0 || state < 0) {
					break;
				}
				ptr++;
			}
		}
	}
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
			if (x_strnicmp(begin, name.c_str(), name.size()) == 0) {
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

	// Reset connection state
	m->last_host_name = "";
	m->last_port = 0;
	m->last_tls_host.clear();
	m->last_tls_port = 0;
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

void WebContext::set_http_proxy(std::string const &proxy)
{
	m->http_proxy = WebProxy();
	m->http_proxy.server = proxy;
}

void WebContext::set_https_proxy(std::string const &proxy, bool allow_http_fallback)
{
	m->https_proxy = WebProxy();
	m->https_proxy.server = proxy;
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
	auto test_decode = [](char const *input)->std::string {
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

