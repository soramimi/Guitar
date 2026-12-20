#include <ai/AiHttp.h>
#include <inet/webclient.h>
#include <QCoreApplication>
#include <QSslConfiguration>
#include <iostream>
#include <cstdlib>
#include <thread>
#include <chrono>

#ifdef __linux__
#include <netdb.h>
#include <poll.h>

// A deterministic pending TCP connection without relying on an external address.
static bool stall_connect;
extern "C" int __real_connect(int, const sockaddr *, socklen_t);
extern "C" int __wrap_connect(int fd, const sockaddr *addr, socklen_t len)
{
	if (!stall_connect) return __real_connect(fd, addr, len);
	errno = EINPROGRESS;
	return -1;
}
extern "C" int __real_poll(pollfd *, nfds_t, int);
extern "C" int __wrap_poll(pollfd *fds, nfds_t count, int timeout)
{
	if (!stall_connect) return __real_poll(fds, count, timeout);
	return __real_poll(nullptr, 0, timeout);
}

extern "C" int __real_getaddrinfo(const char *, const char *, const addrinfo *, addrinfo **);
extern "C" int __wrap_getaddrinfo(const char *host, const char *port, const addrinfo *hints, addrinfo **out)
{
	std::string_view name(host ? host : "");
	if (name == "slow.invalid" || (name == "race.invalid" && hints->ai_family == AF_INET6)) {
		std::this_thread::sleep_for(std::chrono::seconds(8));
		return EAI_NONAME;
	}
	if (name == "race.invalid") host = "127.0.0.1";
	return __real_getaddrinfo(host, port, hints, out);
}
#endif

// A persistent test server returns the ordinal of each request on its socket.
// A new connection therefore starts at 1 even when it uses the same address.
static int sequence(std::string const &scenario, std::string const &base)
{
	WebContext context;
	context.set_http_version(WebClient::HTTP_1_1);
	const char *ca = std::getenv("PROBE_CA");
	if (ca && !context.load_cacert(ca)) return 20;
	if (!ai_proxy::configure(context, QUrl(QString::fromStdString(base)))) return 21;
	WebClient client(&context);
	WebClient::RequestOption options;
	options.timeout_ms = 1500;
	options.keep_alive = true;
	InetClient::Post post{"text/plain", {}, {'p'}};
	auto send = [&](InetClient::Request const &request, bool upload = false) {
		const int status = upload ? client.post(request, &post, options) : client.get(request, options);
		if (status == 200) {
			std::cout.write(client.content_data(), client.content_length());
		} else if (status < 0 && !client.content_length() && !client.response().code) {
			std::cout << '-';
		} else {
			std::cout << '?';
		}
	};
	auto get = [&](std::string const &path) { send(InetClient::Request(base + path)); };

	if (scenario == "keep-route") {
		get("/ok");
		get("/again");
		// Same TCP endpoint, but now the request must go through a forward proxy.
		context.set_http_proxy(base);
		get("/ok");
		context.set_http_proxy({});
		get("/ok");
	} else if (scenario == "keep-legacy") {
		client.set_http_version(WebClient::HTTP_1_0);
		get("/explicit");
		get("/again");
		get("/again");
	} else if (scenario == "keep-limit") {
		get("/ok");
		options.max_response_size = 1;
		get("/large");
		if (client.error().code() != InetClient::Error::ResponseTooLarge) return 26;
		get("/ok");
	} else if (scenario == "keep-auth") {
		for (auto value : {"first", "first", "second"}) {
			InetClient::Request request(base + "/ok");
			request.set_basic_authorization("dummy", value);
			send(request);
		}
		for (auto value : {"first", "first", "second"}) {
			send(InetClient::Request(base + "/ok", {std::string("Authorization: Bearer ") + value}));
		}
		get("/ok?key=one");
		get("/ok?key=one");
		get("/ok?key=two");
	} else if (scenario == "keep-proxy") {
		get("/ok");
		get("/again");
		auto proxy = context.http_proxy();
		if (!proxy) return 22;
		WebProxy changed = *proxy;
		changed.password = "new";
		context.set_proxy(changed);
		get("/ok");
		send(InetClient::Request("http://other.invalid:8181/ok"));
		send(InetClient::Request("http://other.invalid:8182/ok"));
	} else if (scenario == "keep-trust") {
		get("/ok");
		get("/again");
		context.set_strict_certificate_verification(false);
		get("/ok");
		context.set_strict_certificate_verification(true);
		get("/ok");
		if (!ca || !context.load_cacert(ca)) return 23;
		get("/ok");
	} else if (scenario == "keep-stop") {
		get("/ok");
		options.keep_alive = false;
		get("/again");
		options.keep_alive = true;
		get("/ok");
		client.close();
		get("/ok");
		send(InetClient::Request(base + "/ok", {"Connection: close"}));
		get("/ok");
	} else if (scenario == "keep-abort") {
		get("/ok");
		options.cancelled = std::make_shared<std::atomic_bool>(false);
		std::jthread trigger([token = options.cancelled] {
			std::this_thread::sleep_for(std::chrono::milliseconds(120));
			token->store(true);
		});
		get("/stall");
		trigger.join();
		if (client.error().code() != InetClient::Error::Cancelled) return 24;
		options.cancelled.reset();
		get("/ok");
		options.timeout_ms = 180;
		get("/stall");
		if (client.error().code() != InetClient::Error::Timeout) return 25;
		options.timeout_ms = 1500;
		get("/ok");
	} else {
		get("/ok");
		const auto action = scenario.substr(5);
		send(InetClient::Request(base + "/" + action), action == "drop");
		if (action == "stale") std::this_thread::sleep_for(std::chrono::milliseconds(80));
		get("/again");
	}
	return 0;
}

int main(int argc, char **argv)
{
	if (argc == 4 && std::string_view(argv[2]) == "no-app") {
		AiHttp client;
		if (client.get(InetClient::Request(argv[3])) != -1 ||
		        client.error() != AiHttp::Error::NotInitialized || client.error_message().isEmpty()) return 12;
		return 0;
	}
	QCoreApplication app(argc, argv);
	if (argc != 4) return 2;
	const std::string backend = argv[1];
	const std::string scenario = argv[2];
	InetClient::Request request(argv[3]);
	if (scenario == "proxy" || scenario == "legacy") {
		request.add_header("Authorization: Bearer DUMMY_ORIGIN");
		request.add_header("proxy-Authorization: DUMMY_INJECTED");
	}
	InetClient::Post post{"text/plain", {}, {'p', 'i', 'n', 'g'}};
	auto run = [&](auto &client) {
		int status = scenario == "post" ? client.post(request, &post) : client.get(request);
		std::cout << status << ' ';
		std::cout.write(client.content_data(), client.content_length());
	};
	const bool cancel = scenario.ends_with("-cancel");
	const bool timed = cancel || scenario.ends_with("-timeout");
	auto token = std::make_shared<std::atomic_bool>(false);
	std::jthread trigger;
	if (cancel && scenario != "pre-cancel" && scenario != "dns-cancel") {
		trigger = std::jthread([token] {
			std::this_thread::sleep_for(std::chrono::milliseconds(150));
			token->store(true);
		});
	}
	if (backend == "qt") {
		if (auto ca = std::getenv("PROBE_CA")) {
			auto config = QSslConfiguration::defaultConfiguration();
			config.setCaCertificates(QSslCertificate::fromPath(ca));
			QSslConfiguration::setDefaultConfiguration(config);
		}
		if (timed) {
			AiHttp client(token, cancel ? 3000 : 250);
			auto expected = cancel ? AiHttp::Error::Cancelled : AiHttp::Error::Timeout;
			if (client.get(request) != -1 || client.error() != expected || client.content_length()) return 7;
			token->store(false);
			return client.get(InetClient::Request(std::getenv("PROBE_RETRY"))) == 200 ? 0 : 8;
		}
		AiHttp client({}, 2500);
		if (scenario == "bounded") {
			const auto status = client.get(request);
			std::cout << status << ' ' << client.content_length() << ' ' << (client.error() == AiHttp::Error::ResponseTooLarge);
			return 0;
		}
		run(client);
	} else if (backend == "web") {
		WebClient::initialize();
		if (scenario.starts_with("keep-")) return sequence(scenario, argv[3]);
		if (scenario == "self-test") {
			WebClient::self_test();
			return 0;
		}
		WebContext context;
		if ((scenario == "proxy" || scenario.starts_with("socks-")) && !ai_proxy::configure(context, QUrl(argv[3]))) return 13;
		if (scenario == "legacy") context.set_http_proxy(std::getenv("HTTP_PROXY"));
		WebClient client(&context);
		if (scenario == "bounded") {
			WebClient::RequestOption opt;
			opt.max_response_size = GenerativeAI::max_response_bytes;
			opt.timeout_ms = 2500;
			const auto status = client.get(request, opt);
			std::cout << status << ' ' << client.content_length() << ' ' << (client.error().code() == InetClient::Error::ResponseTooLarge);
			return 0;
		}
		if (scenario == "dns-full") {
			WebClient::RequestOption opt;
			opt.connect_timeout_ms = 30;
			for (int i = 0; i < 8; ++i) {
				if (client.get(request, opt) != -1 || client.error().code() != InetClient::Error::Timeout) return 5;
			}
			if (client.get(request, opt) != -1 || client.error().code() != InetClient::Error::ResolveFailed) return 6;
			return 0;
		}
		if (scenario == "dns-timeout" || scenario == "dns-cancel") {
			WebClient::RequestOption opt;
			opt.connect_timeout_ms = scenario == "dns-timeout" ? 150 : 2500;
			opt.cancelled = std::make_shared<std::atomic_bool>(false);
			std::jthread cancel([token = opt.cancelled, scenario] {
				if (scenario == "dns-cancel") {
					std::this_thread::sleep_for(std::chrono::milliseconds(100));
					token->store(true);
				}
			});
			auto expected = scenario == "dns-timeout" ? InetClient::Error::Timeout : InetClient::Error::Cancelled;
			if (client.get(request, opt) != -1 || client.error().code() != expected ||
			        client.error().stage() != InetClient::Error::Stage::Resolve) return 4;
			return 0;
		}
		if (scenario == "pre-cancel" || scenario == "limit") {
			WebClient::RequestOption opt;
			opt.cancelled = std::make_shared<std::atomic_bool>(scenario == "pre-cancel");
			opt.max_response_size = 4;
			const auto expected = scenario == "pre-cancel" ? InetClient::Error::Cancelled : InetClient::Error::ResponseTooLarge;
			if (client.get(request, opt) != -1 || client.error().code() != expected || client.content_length()) return 3;
			return 0;
		}
		if (auto ca = std::getenv("PROBE_CA"); ca && !context.load_cacert(ca)) return 9;
		if (timed) {
			using Error = InetClient::Error;
			using Stage = Error::Stage;
			WebClient::RequestOption opt;
			opt.cancelled = token;
			opt.timeout_ms = cancel ? 3000 : 250;
			Stage stage = Stage::Receive;
#ifdef __linux__
			if (scenario.starts_with("connect-")) {
				stage = Stage::Connect;
				stall_connect = true;
			}
#endif
			if (scenario.starts_with("socks-")) {
				stage = Stage::Proxy;
			} else if (scenario.starts_with("proxy-")) {
				context.set_https_proxy(argv[3]);
				request = InetClient::Request("https://target.invalid/");
				stage = Stage::Proxy;
			} else if (scenario.starts_with("handshake-")) {
				stage = Stage::Handshake;
			} else if (scenario.starts_with("upload-")) {
				post.data.resize(16 * 1024 * 1024, 'x');
				stage = Stage::Send;
			}
			if (!cancel && (stage == Stage::Connect || stage == Stage::Proxy || stage == Stage::Handshake)) {
				opt.timeout_ms = 3000;
				opt.connect_timeout_ms = 250;
			}
			int status = stage == Stage::Send ? client.post(request, &post, opt) : client.get(request, opt);
#ifdef __linux__
			stall_connect = false;
#endif
			auto expected = cancel ? Error::Cancelled : Error::Timeout;
			if (status != -1 || client.error().code() != expected || client.error().stage() != stage ||
			        client.content_length() || client.response().code) {
				std::cerr << status << " stage=" << (int)client.error().stage() << " " << client.error().what();
				return 10;
			}
			token->store(false);
			context.set_proxy({});
			return client.get(InetClient::Request(std::getenv("PROBE_RETRY"))) == 200 ? 0 : 11;
		}
		run(client);
	} else {
		return 2;
	}
}
