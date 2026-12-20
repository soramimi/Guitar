#include <ai/AiHttp.h>
#include <inet/webclient.h>
#include <QCoreApplication>
#include <iostream>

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
