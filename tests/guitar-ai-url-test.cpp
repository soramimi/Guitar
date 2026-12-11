#include <ai/GenerativeAI.h>
#include <ai/AiApiBridge.h>
#include <QHostAddress>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTimer>
#include <gtest/gtest.h>
#include <utility>

using namespace GenerativeAI;

TEST(AiUrl, ParsesEndpointAuthorities)
{
    Model m;
    struct Endpoint { const char *url, *host; int port; };
    for (const auto &t : {Endpoint{"http://localhost:8080/v1/", "localhost", 8080},
        Endpoint{"https://example.com?x=1", "example.com", 443},
        Endpoint{"http://[::1]:11434/v1", "::1", 11434},
        Endpoint{"http://localhost:65535", "localhost", 65535},
        Endpoint{"http://localhost:8080abc", "", 0},
        Endpoint{"http://localhost:99999999999999999999", "", 0},
        Endpoint{"http://localhost:65536", "", 0},
        Endpoint{"http://localhost:0", "", 0},
        Endpoint{"http://localhost:-1", "", 0},
        Endpoint{"http://localhost:", "", 0},
        Endpoint{"http://::1:8080", "", 0}}) {
        SCOPED_TRACE(t.url);
        m.set_endpoint_url(t.url);
        EXPECT_EQ(m.host(), t.host);
        EXPECT_EQ(m.port(), t.port);
    }
}

TEST(AiUrl, ParsesModelUris)
{
    Model m;
    struct URI { const char *uri, *host; int port; const char *name; };
    for (const auto &t : {URI{"ollama:///gemma4:latest", "localhost", 11434, "gemma4:latest"},
        URI{"lmstudio:///vendor/model", "localhost", 1234, "vendor/model"},
        URI{"llamacpp://localhost:8080/", "localhost", 8080, ""},
        URI{"ollama://[::1]:11435/gemma4:latest", "::1", 11435, "gemma4:latest"},
        URI{"lmstudio://server/vendor/model", "server", 1234, "vendor/model"},
        URI{"llamacpp://localhost", "localhost", 8080, ""},
        URI{"ollama://localhost:8080abc/model", "", 0, "model"},
        URI{"openrouter:vendor/model:free", "", 443, "vendor/model:free"},
        URI{"gpt-test", "", 0, "gpt-test"}}) {
        SCOPED_TRACE(t.uri);
        m.parse_model(t.uri);
        EXPECT_EQ(m.host(), t.host);
        EXPECT_EQ(m.port(), t.port);
        EXPECT_EQ(m.model_name(), t.name);
    }
}

TEST(AiUrl, ClearingEndpointRestoresUriAuthorityAndKeepsEditedModel)
{
    Model local(ProviderID::Ollama, "ollama://[::1]:11435/gemma4");
    local.model_name_ = "edited";
    local.set_endpoint_url("http://localhost:2222/api/generate");
    EXPECT_EQ(local.port(), 2222);
    local.set_endpoint_url({});
    EXPECT_EQ(local.host(), "::1");
    EXPECT_EQ(local.port(), 11435);
    EXPECT_EQ(local.model_name(), "edited");
}

TEST(AiUrl, DetectsMergeProvider)
{
    EXPECT_EQ(Model::from_name("merge:vendor/model").provider_id(), ProviderID::Merge);
}

TEST(AiUrl, RewritesIpv6AuthorityAndKeepsModelsQuery)
{
    Model local(ProviderID::Ollama, "ollama://[::1]:11435/gemma4");
    EndPoint endpoint;
    Credential cred;
    endpoint.set_chat_endpoint_url("http://localhost:8080/v1/chat/completions");
    auto rewritten = endpoint.url_chat(local, cred, false, HostPort{"::1", 11435});
    EXPECT_EQ(rewritten, "http://[::1]:11435/v1/chat/completions");
    endpoint.set_chat_endpoint_url("http://localhost:8080/v1?tenant=abc");
    EXPECT_EQ(endpoint.url_models(cred, ""), "http://localhost:8080/v1/models?tenant=abc");
}

TEST(AiUrl, ExpandsCloudflareAccountOnlyForChatRequests)
{
    Model model(ProviderID::Cloudflare, "cloudflare:dummy-model");
    const std::string account = "0123456789abcdef0123456789abcdef";
    const Credential auth{account + ":DUMMY_TOKEN"};
    const std::string path = "/client/v4/accounts/";
    const std::string templated = "https://api.cloudflare.com" + path + "{{ACCOUNT}}/ai/run";

    const auto preview = make_request(model.provider_id(), model, {});
    EXPECT_EQ(preview.endpoint.url_chat(model, {}, false), templated);
    const auto defaultRequest = make_request(model.provider_id(), model, auth);
    EXPECT_EQ(defaultRequest.endpoint.url_chat(model, auth, true),
              "https://api.cloudflare.com" + path + account + "/ai/run");
    EXPECT_EQ(defaultRequest.header, (std::vector<std::string>{"Authorization: Bearer DUMMY_TOKEN"}));

    for (const auto &segment : {std::string("{{ACCOUNT}}"), account}) {
        const std::string endpoint = "https://api.cloudflare.com:8443" + path + segment +
                                    "/ai/v1/chat/completions?tenant=test";
        model.set_endpoint_url(endpoint);
        const auto request = make_request(model.provider_id(), model, auth);
        EXPECT_EQ(request.endpoint.url_chat(model, auth, false), endpoint);
        EXPECT_EQ(request.endpoint.url_chat(model, auth, true),
                  "https://api.cloudflare.com:8443" + path + account + "/ai/v1/chat/completions?tenant=test");
        EXPECT_EQ(request.header, (std::vector<std::string>{"Authorization: Bearer DUMMY_TOKEN"}));
    }
}

TEST(AiUrl, RejectsInvalidCloudflareTemplatesAndAccountIds)
{
    Model model(ProviderID::Cloudflare, "cloudflare:dummy-model");
    const std::string account = "0123456789abcdef0123456789abcdef";
    const Credential auth{account + ":DUMMY_TOKEN"};
    for (const char *url : {
             "https://api.cloudflare.com.example.invalid/client/v4/accounts/{{ACCOUNT}}/ai/run",
             "https://user@api.cloudflare.com/client/v4/accounts/{{ACCOUNT}}/ai/run",
             "http://api.cloudflare.com/client/v4/accounts/{{ACCOUNT}}/ai/run",
             "https://api.cloudflare.com/other/{{ACCOUNT}}/ai/run",
             "https://api.cloudflare.com/client/v4/accounts/{{ACCOUNT}}/ai/run?other={{ACCOUNT}}",
             "https://api.cloudflare.com/client/v4/accounts/%7B%7BACCOUNT%7D%7D/ai/run?other={{ACCOUNT}}"}) {
        SCOPED_TRACE(url);
        model.set_endpoint_url(url);
        const auto request = make_request(model.provider_id(), model, auth);
        EXPECT_TRUE(request.endpoint.url_chat(model, auth, true).empty());
        EXPECT_TRUE(request.header.empty());
    }

    model.set_endpoint_url({});
    for (const auto &key : {std::string{}, std::string(":DUMMY_TOKEN"), std::string("bad/id:DUMMY_TOKEN"),
                            account + "%2f:DUMMY_TOKEN", account + ":"}) {
        const Credential invalid{key};
        const auto request = make_request(model.provider_id(), model, invalid);
        EXPECT_TRUE(request.endpoint.url(EndPoint::Type::Chat, model, invalid, {}).empty());
    }
}

TEST(AiUrl, UsesLocalDefaultsAndKeepsExplicitCustomPaths)
{
    Model local(ProviderID::LLAMACPP, "llamacpp://[::1]/");
    auto request = make_request(local.provider_id(), local, {});
    EXPECT_EQ(request.model_name, "default");
    EXPECT_EQ(request.endpoint.url_chat(local, {}, true), "http://[::1]:8080/v1/chat/completions");

    local.set_endpoint_url("http://localhost");
    request = make_request(local.provider_id(), local, {});
    EXPECT_EQ(request.endpoint.url_chat(local, {}, true), "http://localhost/v1/chat/completions");

    Model custom(ProviderID::Custom, "dummy");
    custom.set_endpoint_url("http://localhost/service/invoke?tenant=test");
    request = make_request(custom.provider_id(), custom, {});
    EXPECT_EQ(request.endpoint.url_chat(custom, {}, true), custom.endpoint_url());
}

TEST(AiUrl, SendsLocalProviderChatToCorrectPath)
{
    const struct {
        ProviderID provider;
        std::string_view scheme;
        std::string_view chatPath;
    } providers[] = {
        {ProviderID::Ollama, "ollama", "/api/generate"},
        {ProviderID::LMStudio, "lmstudio", "/v1/completions"},
        {ProviderID::LLAMACPP, "llamacpp", "/v1/chat/completions"},
    };

    for (auto address : {QHostAddress::LocalHost, QHostAddress::LocalHostIPv6}) {
        QByteArray received;
        QByteArray expected;
        QString received_model;
        QTcpServer server;
        ASSERT_TRUE(server.listen(address)) << qPrintable(server.errorString());
        const std::string host = address == QHostAddress::LocalHost ? "127.0.0.1" : "[::1]";
        const std::string authority = host + ':' + std::to_string(server.serverPort());
        const std::string base = "http://" + authority;
        QObject::connect(&server, &QTcpServer::newConnection, &server, [&] {
            while (auto *socket = server.nextPendingConnection()) {
                QObject::connect(socket, &QTcpSocket::readyRead, socket, [&, socket, input = QByteArray{}]() mutable {
                    input += socket->readAll();
                    const auto header_end = input.indexOf("\r\n\r\n");
                    if (header_end < 0) return;
                    const auto request = QJsonDocument::fromJson(input.mid(header_end + 4));
                    if (!request.isObject()) return;
                    received = input.left(input.indexOf("\r\n"));
                    received_model = request.object().value("model").toString();
                    const QByteArray status = received.startsWith(expected) ? "200 OK" : "404 Not Found";
                    const QByteArray body = R"({"response":"mock reply","done":true,"object":"chat.completion","choices":[{"message":{"role":"assistant","content":"mock reply"},"finish_reason":"stop"}]})";
                    socket->write("HTTP/1.1 " + status + "\r\nContent-Type: application/json\r\nContent-Length: " +
                                  QByteArray::number(body.size()) + "\r\nConnection: close\r\n\r\n" + body);
                    socket->disconnectFromHost();
                });
            }
        });
        for (const auto &entry : providers) {
            const bool uses_default_model = entry.provider == ProviderID::LLAMACPP;
            Model model(entry.provider, std::string(entry.scheme) + "://" + authority + (uses_default_model ? "/" : "/dummy"));
            const std::string fullPath = "/prefix" + std::string(entry.chatPath);
            const std::string prefix = entry.provider == ProviderID::LLAMACPP ? "/prefix/v1/" : "/prefix/";
            const std::pair<std::string, std::string> paths[] = {
                {{}, std::string(entry.chatPath)},
                {"/prefix", fullPath + "?tenant=test"},
                {prefix, fullPath + "?tenant=test"},
                {fullPath, fullPath + "?tenant=test"},
                {fullPath + "/", fullPath + "/?tenant=test"},
            };
            for (const auto &[overridePath, expectedPath] : paths) {
                SCOPED_TRACE(host + overridePath + " -> " + expectedPath);
                model.set_endpoint_url(overridePath.empty() ? std::string{} : base + overridePath + "?tenant=test#preview");
                expected = QByteArray::fromStdString("POST " + expectedPath + " HTTP/");
                received.clear();
                received_model.clear();
                AiApiBridge bridge(model, {});
                auto cancelled = std::make_shared<std::atomic_bool>(false);
                bridge.set_cancellation_token(cancelled);
                QTimer deadline;
                deadline.setSingleShot(true);
                QObject::connect(&deadline, &QTimer::timeout, &deadline, [cancelled] { cancelled->store(true); });
                deadline.start(2000);
                const auto result = bridge.request("synthetic prompt", {});
                EXPECT_FALSE(result.is_error()) << result.error_message();
                EXPECT_EQ(result.content(), "mock reply");
                EXPECT_TRUE(received.startsWith(expected)) << received.constData();
                EXPECT_EQ(received_model.toStdString(), uses_default_model ? "default" : "dummy");
            }
        }
    }
}
