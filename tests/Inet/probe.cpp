#include <ai/AiHttp.h>
#include <inet/webclient.h>
#include <QCoreApplication>
#include <iostream>
#include <thread>
#include <chrono>

#ifdef __linux__
#include <netdb.h>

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

int main(int argc, char **argv)
{
	QCoreApplication app(argc, argv);
	if (argc != 4) return 2;
	const std::string backend = argv[1];
	const std::string scenario = argv[2];
	InetClient::Request request(argv[3]);
	InetClient::Post post{"text/plain", {}, {'p', 'i', 'n', 'g'}};
	auto run = [&](auto &client) {
		int status = scenario == "post" ? client.post(request, &post) : client.get(request);
		std::cout << status << ' ';
		std::cout.write(client.content_data(), client.content_length());
	};
	if (backend == "qt") {
		AiHttp client;
		run(client);
	} else if (backend == "web") {
		WebClient::initialize();
		WebContext context;
		WebClient client(&context);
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
		run(client);
	} else {
		return 2;
	}
}
