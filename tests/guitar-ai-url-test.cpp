#include <ai/GenerativeAI.h>
#include <ai/AiApiBridge.h>
#include <ai/CommitMessageGenerator.h>
#include <QCoreApplication>
#include <QHostAddress>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTimer>
#include <QUrlQuery>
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
    EXPECT_TRUE(endpoint.url_chat(local, cred, false, HostPort{"invalid host", 11435}).empty());
    EXPECT_TRUE(endpoint.url_chat(local, cred, false, HostPort{"::1", 65536}).empty());
    endpoint.set_chat_endpoint_url("http://localhost:8080/v1?tenant=abc");
    EXPECT_EQ(endpoint.url_models(Model(ProviderID::Custom, "dummy"), cred, ""), "http://localhost:8080/v1/models?tenant=abc");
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

TEST(AiUrl, KeepsEncodedPathsQueriesAndFragmentsWhenBuildingEndpoints)
{
    Model model(ProviderID::Custom, "dummy");
    model.set_endpoint_url("http://localhost/v1%2Fteam/chat/completions?tenant=abc#report");
    auto request = make_request(model.provider_id(), model, {});
    EXPECT_EQ(request.request_url(EndPoint::Type::Chat, model, {}).url, model.endpoint_url());
    EXPECT_EQ(request.request_url(EndPoint::Type::Models, model, {}).url,
              "http://localhost/v1%2Fteam/models?tenant=abc#report");

    model.set_endpoint_url("http://localhost/v1?tail=/chat/completions#report");
    request = make_request(model.provider_id(), model, {});
    EXPECT_EQ(request.request_url(EndPoint::Type::Chat, model, {}).url, model.endpoint_url());
    EXPECT_EQ(request.request_url(EndPoint::Type::Models, model, {}).url,
              "http://localhost/v1/models?tail=/chat/completions#report");
    model.set_endpoint_url("http://localhost");
    request = make_request(model.provider_id(), model, {});
    EXPECT_EQ(request.request_url(EndPoint::Type::Chat, model, {}).url, model.endpoint_url());
    EXPECT_EQ(request.request_url(EndPoint::Type::Models, model, {}).url, "http://localhost/models");
}

TEST(AiUrl, RequestsDerivedModelListWithoutTheFragment)
{
    QByteArray received;
    QTcpServer server;
    ASSERT_TRUE(server.listen(QHostAddress::LocalHost));
    QObject::connect(&server, &QTcpServer::newConnection, &server, [&] {
        auto *socket = server.nextPendingConnection();
        QObject::connect(socket, &QTcpSocket::readyRead, socket, [&, socket] {
            received += socket->readAll();
            if (!received.contains("\r\n\r\n")) return;
            const QByteArray body = R"({"data":[{"id":"mock-model"}]})";
            socket->write("HTTP/1.1 200 OK\r\nContent-Length: " + QByteArray::number(body.size()) +
                          "\r\nConnection: close\r\n\r\n" + body);
            socket->disconnectFromHost();
        });
    });
    Model model(ProviderID::Custom, "dummy");
    model.set_endpoint_url("http://127.0.0.1:" + std::to_string(server.serverPort()) + "/v1/chat/completions?tenant=abc#report");
    AiApiBridge bridge(model, {});
    auto cancelled = std::make_shared<std::atomic_bool>(false);
    bridge.set_cancellation_token(cancelled);
    QTimer::singleShot(2000, &server, [cancelled] { cancelled->store(true); });
    const auto models = bridge.queryModels();
    ASSERT_TRUE(models);
    ASSERT_EQ(models->list.size(), 1u);
    EXPECT_EQ(models->list.front().id, "mock-model");
    EXPECT_TRUE(received.startsWith("GET /v1/models?tenant=abc HTTP/"));
    EXPECT_FALSE(received.contains("#report"));
}

TEST(AiUrl, BuildsGeminiPathsAndReplacesGeneratedQueryItems)
{
    const std::string secret = "key-%+&=# 空";
    const std::string token = "page-%+&=# 空";
    const Credential credential{secret};
    Model model(ProviderID::Google, "models/name with+slash/part");
    for (const auto *path : {"/prefix%2Fteam/v1beta/models/previous:generateContent", "/prefix%2Fteam/v1beta/models",
                             "/prefix%2Fteam/v1beta"}) {
        SCOPED_TRACE(path);
        model.set_endpoint_url(std::string("https://generativelanguage.googleapis.com:8443") + path +
            "?tenant=abc&key=old&%6Bey=duplicate&pageToken=old&pageToken=duplicate&marker=/models/other#report");
        const auto request = make_request(model.provider_id(), model, credential);
        const auto chat = request.request_url(EndPoint::Type::Chat, model, credential);
        const auto listing = request.request_url(EndPoint::Type::Models, model, credential, token);
        ASSERT_EQ(chat.error, EndpointError::None);
        ASSERT_EQ(listing.error, EndpointError::None);
        const QUrl chatUrl(QString::fromStdString(chat.url));
        const QUrl modelsUrl(QString::fromStdString(listing.url));
        EXPECT_EQ(chatUrl.path(QUrl::FullyEncoded).toStdString(), "/prefix%2Fteam/v1beta/models/name%20with%2Bslash%2Fpart:generateContent");
        EXPECT_EQ(modelsUrl.path(QUrl::FullyEncoded).toStdString(), "/prefix%2Fteam/v1beta/models");
        for (const QUrl &url : {chatUrl, modelsUrl}) {
            const QUrlQuery query(url);
            EXPECT_EQ(url.port(), 8443);
            EXPECT_EQ(url.fragment().toStdString(), "report");
            EXPECT_EQ(query.queryItemValue("tenant").toStdString(), "abc");
            EXPECT_EQ(query.queryItemValue("marker").toStdString(), "/models/other");
            EXPECT_EQ(query.allQueryItemValues("key", QUrl::FullyDecoded), QStringList{QString::fromStdString(secret)});
        }
        EXPECT_EQ(QUrlQuery(modelsUrl).allQueryItemValues("pageToken", QUrl::FullyDecoded),
                  QStringList{QString::fromStdString(token)});
    }

    Model custom(ProviderID::Custom, "dummy");
    custom.set_endpoint_url("https://generativelanguage.googleapis.com.example.invalid/v1?marker=/models/other&cursor=old&cursor=duplicate");
    const auto request = make_request(custom.provider_id(), custom, credential);
    const auto models = request.request_url(EndPoint::Type::Models, custom, credential, token);
    ASSERT_EQ(models.error, EndpointError::None);
    const QUrl url(QString::fromStdString(models.url));
    const QUrlQuery query(url);
    EXPECT_EQ(url.path().toStdString(), "/v1/models");
    EXPECT_FALSE(query.hasQueryItem("key"));
    EXPECT_FALSE(query.hasQueryItem("pageToken"));
    EXPECT_EQ(query.allQueryItemValues("cursor", QUrl::FullyDecoded), QStringList{QString::fromStdString(token)});
}

TEST(AiUrl, BuildsDefaultProviderUrlsAndCredentials)
{
    const struct {
        ProviderID provider;
        std::string_view endpoint;
        std::vector<std::string> headers;
    } cases[] = {
        {ProviderID::OpenAI_responses, "https://api.openai.com/v1/responses", {"Authorization: Bearer DUMMY"}},
        {ProviderID::Anthropic, "https://api.anthropic.com/v1/messages", {"x-api-key: DUMMY", "anthropic-version: 2023-06-01"}},
        {ProviderID::Merge, "https://api-gateway.merge.dev/v1/chat/completions", {"Authorization: Bearer DUMMY"}},
        {ProviderID::Google, "https://generativelanguage.googleapis.com/v1beta/models/dummy:generateContent?key=DUMMY", {}},
    };
    for (const auto &test : cases) {
        Model model(test.provider, "dummy");
        const Credential credential{"DUMMY"};
        const auto request = make_request(model.provider_id(), model, credential);
        const auto output = request.request_url(EndPoint::Type::Chat, model, credential);
        EXPECT_EQ(output.error, EndpointError::None);
        EXPECT_EQ(output.url, test.endpoint);
        EXPECT_EQ(request.header, test.headers);
    }
}

TEST(AiUrl, ReportsInvalidEndpointsBeforeOpeningAConnection)
{
    int connections = 0;
    QTcpServer server;
    ASSERT_TRUE(server.listen(QHostAddress::LocalHost));
    QObject::connect(&server, &QTcpServer::newConnection, &server, [&] {
        ++connections;
        server.nextPendingConnection()->disconnectFromHost();
    });
    const auto host = "127.0.0.1:" + std::to_string(server.serverPort());
    const auto base = "http://" + host;
    const std::pair<std::string, EndpointError> cases[] = {
        {"ftp://" + host, EndpointError::InvalidScheme},
        {"https:///v1", EndpointError::MissingHost},
        {"http://::1/v1", EndpointError::InvalidHost},
        {"http://127.0.0.1:", EndpointError::InvalidPort},
        {"http://127.0.0.1: 80", EndpointError::InvalidPort},
        {"http://127.0.0.1:80 ", EndpointError::InvalidPort},
        {"http://127.0.0.1:８０", EndpointError::InvalidPort},
        {"http://name:DUMMY_SECRET@" + host, EndpointError::UserInfo},
        {base + "/broken%XX?key=DUMMY_SECRET", EndpointError::InvalidUrl},
        {base + "/path" + std::string("\0suffix", 7), EndpointError::InvalidUrl},
    };
    for (const auto &[url, error] : cases) {
        Model model(ProviderID::Custom, "draft");
        model.set_endpoint_url(url);
        AiApiBridge bridge(model, {"DUMMY_SECRET"});
        const auto result = bridge.request("test", {});
        EXPECT_EQ(result.d.endpoint_error, error);
        EXPECT_TRUE(result.is_error());
        EXPECT_FALSE(result.error_message().empty());
        EXPECT_EQ(result.error_message().find("DUMMY_SECRET"), std::string::npos);
        EXPECT_EQ(result.error_message().find(host), std::string::npos);
    }
    QCoreApplication::processEvents();
    EXPECT_EQ(connections, 0);

    Model model(ProviderID::Cloudflare, "dummy");
    AiApiBridge bridge(model, {":DUMMY_SECRET"});
    EXPECT_EQ(bridge.request("test", {}).d.endpoint_error, EndpointError::MissingCloudflareCredential);
    bridge.set_ai_model(model, {"bad-account:DUMMY_SECRET"});
    EXPECT_EQ(bridge.request("test", {}).d.endpoint_error, EndpointError::InvalidCloudflareAccount);

    Model commitModel(ProviderID::Custom, "dummy");
    commitModel.set_endpoint_url("http://127.0.0.1:");
    CommitMessageGenerator generator(commitModel, {}, {"synthetic diff", "", ""});
    generator.set_ai_model(commitModel, {});
    const auto result = CommitMessageGenerator::parse_response(commitModel, generator.request());
    EXPECT_TRUE(result.error);
    EXPECT_NE(result.error_message.find("1 to 65535"), std::string::npos);
}

TEST(AiUrl, AcceptsIdnIpv6ScopeAndEncodedPath)
{
    for (const auto *url : {"HTTPS://例え.テスト/api/a%2Fb?data=%25", "http://[fe80::1%25eth0]:12345/path"}) {
        Model model(ProviderID::Custom, "dummy");
        model.set_endpoint_url(url);
        const auto request = make_request(model.provider_id(), model, {});
        const auto result = request.request_url(EndPoint::Type::Chat, model, {});
        EXPECT_EQ(result.error, EndpointError::None);
        EXPECT_FALSE(result.url.empty());
    }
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
