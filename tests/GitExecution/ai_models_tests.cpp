#include <ai/AiApiBridge.h>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTimer>
#include <QUrlQuery>
#include <gtest/gtest.h>
#include <array>
#include <functional>

using namespace GenerativeAI;

namespace {
struct Reply {
    QByteArray body;
    int status = 200;
};

class ModelListServer {
public:
    std::vector<QByteArray> targets;
    QByteArray request;
    std::function<Reply(size_t)> reply;
    QTcpServer server;

    bool listen(QHostAddress address = QHostAddress::LocalHost)
    {
        QObject::connect(&server, &QTcpServer::newConnection, &server, [&] {
            auto *socket = server.nextPendingConnection();
            QObject::connect(socket, &QTcpSocket::readyRead, socket, [&, socket, input = QByteArray{}]() mutable {
                input += socket->readAll();
                if (!input.contains("\r\n\r\n")) return;
                const auto request_line = input.left(input.indexOf("\r\n")).split(' ');
                if (request_line.size() < 3) return;
                EXPECT_EQ(request_line.front(), QByteArray("GET"));
                targets.push_back(request_line[1]);
                request = input;
                const auto response = reply(targets.size() - 1);
                socket->write("HTTP/1.1 " + QByteArray::number(response.status) + " Mock\r\nContent-Type: application/json\r\n" +
                              "Content-Length: " + QByteArray::number(response.body.size()) +
                              "\r\nConnection: close\r\n\r\n" + response.body);
                socket->disconnectFromHost();
            });
        });
        return server.listen(address);
    }

    std::string authority() const
    {
        const std::string host = server.serverAddress() == QHostAddress::LocalHostIPv6 ? "[::1]" : "127.0.0.1";
        return host + ':' + std::to_string(server.serverPort());
    }

    std::string url() const
    {
        return "http://" + authority();
    }
};

std::optional<AiResult::Models> list_models(const Model &model, const Credential &credential = {})
{
    AiApiBridge bridge(model, credential);
    auto cancelled = std::make_shared<std::atomic_bool>(false);
    bridge.set_cancellation_token(cancelled);
    QTimer deadline;
    deadline.setSingleShot(true);
    QObject::connect(&deadline, &QTimer::timeout, &deadline, [cancelled] {
        ADD_FAILURE() << "Model query did not finish";
        cancelled->store(true);
    });
    deadline.start(3000);
    return bridge.queryModels();
}

Model gemini_model(const ModelListServer &server)
{
    Model model(ProviderID::Google, "draft-model");
    model.set_endpoint_url(server.url() + "/prefix%2Fteam/v1beta/models/draft-model:generateContent?tenant=abc&pageSize=2#panel");
    return model;
}

QUrlQuery request_query(const QByteArray &target)
{
    return QUrlQuery(QUrl::fromEncoded(target));
}
}

TEST(AiModels, RequestsLocalProviderListsAndParsesTheirIds)
{
    const struct {
        ProviderID provider;
        std::string scheme;
        std::string versioned_base;
        std::string chat_path;
        std::string models_path;
        QByteArray body;
        std::array<std::string, 2> ids;
    } providers[] = {
        {ProviderID::Ollama, "ollama", "/api/", "/api/generate", "/api/tags",
         R"({"models":[{"model":"llama:latest","name":"ignored-alias"},{"name":"gemma:3b"}]})", {"llama:latest", "gemma:3b"}},
        {ProviderID::LMStudio, "lmstudio", "/v1/", "/v1/completions", "/v1/models",
         R"({"data":[{"id":"lm/studio"},{"model":"legacy-id"}]})", {"lm/studio", "legacy-id"}},
        {ProviderID::LLAMACPP, "llamacpp", "/v1/", "/v1/chat/completions", "/v1/models",
         R"({"data":[{"id":"llama","object":"model","created":1740000000,"owned_by":"local"},{"id":"second"}]})", {"llama", "second"}},
    };

    for (auto address : {QHostAddress::LocalHost, QHostAddress::LocalHostIPv6}) {
        ModelListServer server;
        ASSERT_TRUE(server.listen(address));
        const std::string prefix = "/prefix%2Fteam";
        for (const auto &entry : providers) {
            server.reply = [&](size_t) { return Reply{entry.body}; };
            Model model(entry.provider, entry.scheme + "://" + server.authority() + "/draft");
            for (const auto &path : {std::string{}, prefix, prefix + entry.versioned_base, prefix + entry.chat_path}) {
                SCOPED_TRACE(entry.scheme + " " + server.authority() + path);
                server.targets.clear();
                model.set_endpoint_url(path.empty() ? std::string{} : server.url() + path + "?tenant=abc#panel");
                const auto models = list_models(model, {"DUMMY_LIST_TOKEN"});
                ASSERT_TRUE(models);
                ASSERT_EQ(models->list.size(), entry.ids.size());
                EXPECT_EQ(models->list[0].id, entry.ids[0]);
                EXPECT_EQ(models->list[1].id, entry.ids[1]);
                const auto expected = path.empty() ? entry.models_path : prefix + entry.models_path + "?tenant=abc";
                EXPECT_EQ(server.targets, (std::vector<QByteArray>{QByteArray::fromStdString(expected)}));
                EXPECT_TRUE(server.request.contains("Bearer DUMMY_LIST_TOKEN"));
            }
        }
    }
}

TEST(AiModels, FollowsGeminiPageTokenAndKeepsTheEndpointAndQuery)
{
    for (const QByteArray &last : {QByteArray(R"({"models":[{"name":"models/third"}]})"), QByteArray("{}")}) {
        ModelListServer server;
        ASSERT_TRUE(server.listen());
        server.reply = [&](size_t index) -> Reply {
            if (index == 0) return {R"({"models":[{"metadata":{"name":"ignored"},"name":"models/first"},{"name":"second"}],"nextPageToken":"next %+&=# \u7a7a"})"};
            if (index == 1) return {last};
            return {{}, 500};
        };
        const auto models = list_models(gemini_model(server));
        ASSERT_TRUE(models);
        ASSERT_EQ(models->list.size(), last == "{}" ? 2u : 3u);
        EXPECT_EQ(models->list[0].id, "first");
        EXPECT_EQ(models->list[1].id, "second");
        if (last != "{}") EXPECT_EQ(models->list[2].id, "third");
        ASSERT_EQ(server.targets.size(), 2u);
        for (const auto &target : server.targets) {
            EXPECT_TRUE(target.startsWith("/prefix%2Fteam/v1beta/models?"));
            EXPECT_FALSE(target.contains('#'));
            const auto query = request_query(target);
            EXPECT_EQ(query.queryItemValue("tenant").toStdString(), "abc");
            EXPECT_EQ(query.queryItemValue("pageSize").toStdString(), "2");
            EXPECT_FALSE(query.hasQueryItem("cursor"));
        }
        EXPECT_FALSE(request_query(server.targets[0]).hasQueryItem("pageToken"));
        EXPECT_EQ(request_query(server.targets[1]).allQueryItemValues("pageToken", QUrl::FullyDecoded),
                  QStringList{QString::fromUtf8("next %+&=# 空")});
    }
}

TEST(AiModels, StopsGeminiPaginationWhenATokenRepeats)
{
    ModelListServer server;
    ASSERT_TRUE(server.listen());
    server.reply = [](size_t index) -> Reply {
        const QByteArray token = index == 1 ? "B" : "A";
        if (index < 3) return {R"({"models":[{"name":"models/mock"}],"nextPageToken":")" + token + R"("})"};
        return {{}, 500};
    };
    EXPECT_FALSE(list_models(gemini_model(server)));
    ASSERT_EQ(server.targets.size(), 3u);
    EXPECT_EQ(request_query(server.targets[1]).queryItemValue("pageToken").toStdString(), "A");
    EXPECT_EQ(request_query(server.targets[2]).queryItemValue("pageToken").toStdString(), "B");
}

TEST(AiModels, DiscardsGeminiPagesOnHttpOrJsonFailure)
{
    for (const auto &failure : {Reply{R"({"error":{"message":"synthetic"}})", 500}, Reply{R"({"models":[)"},
                                Reply{R"({"models":[{"name":"models/partial"}])"}, Reply{R"({"models":[]} trailing)"},
                                Reply{R"([{"models":[]}])"}, Reply{R"({"models":{}})"},
                                Reply{R"({"models":[],"error":{"message":"synthetic"}})"},
                                Reply{R"({"models":[],"nextPageToken":123})"}}) {
        ModelListServer server;
        ASSERT_TRUE(server.listen());
        server.reply = [&](size_t index) -> Reply {
            if (index == 0) return {R"({"models":[{"name":"models/partial"}],"nextPageToken":"next"})"};
            return failure;
        };
        EXPECT_FALSE(list_models(gemini_model(server)));
        ASSERT_EQ(server.targets.size(), 2u);
        EXPECT_EQ(request_query(server.targets[1]).queryItemValue("pageToken").toStdString(), "next");
    }
}

TEST(AiModels, KeepsExistingCursorPaginationForOpenAiCompatibleProviders)
{
    ModelListServer server;
    ASSERT_TRUE(server.listen());
    server.reply = [](size_t index) -> Reply {
        if (index == 0) return {R"({"data":[{"id":"first","object":"model","created":1740000000,"owned_by":"mock"}],"has_more":true,"next_cursor":"opaque+cursor"})"};
        return {R"({"data":[{"model":"legacy-id","created_at":"yesterday","provider":"mock"}]})"};
    };
    Model model(ProviderID::Custom, "draft");
    model.set_endpoint_url(server.url() + "/v1/chat/completions?tenant=abc");
    const auto models = list_models(model);
    ASSERT_TRUE(models);
    ASSERT_EQ(models->list.size(), 2u);
    EXPECT_EQ(models->list[0].id, "first");
    EXPECT_EQ(models->list[0].object, "model");
    EXPECT_EQ(models->list[0].created, "1740000000");
    EXPECT_EQ(models->list[0].owned_by, "mock");
    EXPECT_EQ(models->list[1].id, "legacy-id");
    EXPECT_EQ(models->list[1].created, "yesterday");
    EXPECT_EQ(models->list[1].owned_by, "mock");
    ASSERT_EQ(server.targets.size(), 2u);
    EXPECT_EQ(request_query(server.targets[1]).queryItemValue("cursor", QUrl::FullyDecoded).toStdString(), "opaque+cursor");
}

TEST(AiModels, AppliesTimeoutToChatAndModelListWithoutDisclosingCredentials)
{
    ModelListServer server;
    ASSERT_TRUE(server.server.listen(QHostAddress::LocalHost));
    AiApiBridge api(gemini_model(server), {"DUMMY_SECRET"});
    api.set_timeout_seconds(1);
    auto cancelled = std::make_shared<std::atomic_bool>(false);
    api.set_cancellation_token(cancelled);
    QTimer::singleShot(4000, &server.server, [cancelled] { cancelled->store(true); });
    const auto response = api.request("Hello", {});
    EXPECT_EQ(response.d.transport_error, TransportError::Timeout);
    EXPECT_FALSE(response.error_message().empty());
    EXPECT_EQ(response.error_message().find("DUMMY_SECRET"), std::string::npos);
    std::string error;
    EXPECT_FALSE(api.queryModels(&error));
    EXPECT_EQ(error, response.error_message());
    EXPECT_FALSE(cancelled->load());
}

TEST(AiModels, CancelledChatCanBeRetriedWithTheSameBridge)
{
    QTcpServer server;
    ASSERT_TRUE(server.listen(QHostAddress::LocalHost));
    Model model(ProviderID::OpenAI_chat_completions, "test");
    model.set_endpoint_url("http://127.0.0.1:" + std::to_string(server.serverPort()) + "/v1/chat/completions");
    AiApiBridge api(model, {"DUMMY_SECRET"});
    api.set_timeout_seconds(2);
    auto token = std::make_shared<std::atomic_bool>(true);
    api.set_cancellation_token(token);
    int requests = 0;
    QObject::connect(&server, &QTcpServer::newConnection, &server, [&] {
        auto *socket = server.nextPendingConnection();
        QObject::connect(socket, &QTcpSocket::readyRead, socket, [&, socket, input = QByteArray{}]() mutable {
            input += socket->readAll();
            if (!input.contains("synthetic prompt")) return;
            if (++requests == 1) {
                token->store(true);
                return;
            }
            QByteArray body = R"({"object":"chat.completion","choices":[{"message":{"role":"assistant","content":"OK"},"finish_reason":"stop"}]})";
            socket->write("HTTP/1.1 200 OK\r\nContent-Length: " + QByteArray::number(body.size()) +
                          "\r\nConnection: close\r\n\r\n" + body);
            socket->disconnectFromHost();
        });
    });

    for (int expected_requests : {0, 1}) {
        const auto result = api.request("synthetic prompt", {});
        EXPECT_EQ(result.d.transport_error, TransportError::Cancelled);
        EXPECT_EQ(requests, expected_requests);
        EXPECT_FALSE(result.error_message().empty());
        EXPECT_EQ(result.error_message().find("DUMMY_SECRET"), std::string::npos);
        token->store(false);
    }
    const auto result = api.request("synthetic prompt", {});
    ASSERT_TRUE(result) << result.error_message();
    EXPECT_EQ(result.content(), "OK");
    EXPECT_EQ(requests, 2);
}
