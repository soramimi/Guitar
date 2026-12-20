// Retain the application's globals/default settings without running its UI main.
#define main guitar_application_main
#include "../../src/main.cpp"
#undef main
#include <gtest/gtest.h>
#include "../../src/Git.h"
#include <QProcess>
#include <QTemporaryDir>
#include <QStandardPaths>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTimer>
#include <QComboBox>
#include <QPushButton>
#include <QSettings>
#include <QSpinBox>
#include "../../src/SettingAiForm.h"
#include "../../src/GenerateCommitMessageDialog.h"
#include <QElapsedTimer>
#include "../../src/ai/AiHttp.h"
#include "../../src/GenerateCommitMessageThread.h"
#include <CommandLine.h>
#include <BasicProcessPosix.h>
#include "../../src/ai/CommitMessageGenerator.h"
#include "../../src/GitProcessThread.h"
#include "../../src/AvatarLoader.h"
#include "../../src/Logger.h"
#include "../../src/Terminal.h"
#include "../../src/EditGitIgnoreDialog.h"
#include "../../src/TextEditDialog.h"
#include "../../src/common/realpath.h"
#include <future>
#include <QThread>
#include <QAction>
#include <QLabel>
#include <QRadioButton>
#include <QKeyEvent>
#include <QMessageBox>
#include <QScopeGuard>
#include <sys/resource.h>

namespace {
QString executable;
QByteArray bytes(std::vector<char> const &v) { return QByteArray(v.data(), v.size()); }
class GitExecution : public ::testing::Test {
protected:
    QTemporaryDir temp{QDir::tempPath() + "/guitar space\"-XXXXXX"};
    QString root;
    QString gitProgram;
    std::unique_ptr<Git> git;
    QByteArray direct(QStringList args) {
        QProcess p;
        p.start(gitProgram, QStringList{"-C", root} + args);
        EXPECT_TRUE(p.waitForFinished(30000));
        EXPECT_EQ(p.exitCode(), 0) << p.readAllStandardError().constData();
        return p.readAllStandardOutput();
    }
    void write(QString const &name, QByteArray const &data = "changed\n") {
        QFile f(root + '/' + name); ASSERT_TRUE(f.open(QIODevice::WriteOnly));
        ASSERT_EQ(f.write(data), data.size());
    }
    QByteArray read(QString const &name) {
        QFile f(root + '/' + name); EXPECT_TRUE(f.open(QIODevice::ReadOnly)); return f.readAll();
    }
    QByteArray ignored(QStringList const &names) {
        QProcess process;
        process.start(gitProgram, {"-C", root, "check-ignore", "--no-index", "-z", "--stdin"});
        EXPECT_TRUE(process.waitForStarted());
        for (auto const &name : names) process.write(name.toUtf8() + '\0');
        process.closeWriteChannel(); EXPECT_TRUE(process.waitForFinished(10000));
        EXPECT_EQ(process.exitCode(), 0) << process.readAllStandardError().constData();
        return process.readAllStandardOutput();
    }
    QStringList staged() {
        QStringList names;
        for (auto const &name : direct({"diff", "--cached", "--name-only", "-z"}).split('\0'))
            if (!name.isEmpty()) names.append(QString::fromUtf8(name));
        return names;
    }
    void SetUp() override {
        ASSERT_TRUE(temp.isValid()); root = temp.path();
        gitProgram = QStandardPaths::findExecutable("git"); ASSERT_FALSE(gitProgram.isEmpty());
        // Test processes never read or modify the user's global/system Git settings.
        qputenv("GIT_CONFIG_GLOBAL", (root + "/global-config").toUtf8());
        qputenv("GIT_CONFIG_NOSYSTEM", "1");
        direct({"init", "-q"}); direct({"config", "user.name", "Test"});
        direct({"config", "user.email", "test@example.invalid"});
        direct({"config", "core.hooksPath", root + "/no-hooks"});
        for (auto name : {"safe", "victim", "safe\" \"victim", "a b.txt", "--all", "a1.txt", "a[1].txt"}) write(name, "base\n");
        direct({"add", "--all"}); direct({"commit", "-qm", "baseline"});
        GitContext ctx; ctx.git_command = gitProgram.toStdString();
        git = std::make_unique<Git>(ctx, root.toStdString(), "", "");
    }
};
}
TEST(CommandArguments, LegacyRoundTripAndNulRejection)
{
    std::vector<std::string> args{"git", "", "a b", "\"", "a\"\"b", "\t\n", "path\\", "日本語"};
    std::string line;
    for (auto const &arg : args) { if (!line.empty()) line += ' '; line += process::command::quote(arg); }
    EXPECT_EQ(process::command::split(line), args);
    EXPECT_THROW(process::command::validate({"git", std::string("a\0b", 3)}), std::invalid_argument);
    EXPECT_THROW(process::command::split("\"unfinished"), std::invalid_argument);
}
TEST(CommandArguments, WindowsQuotesEmptyAndTrailingBackslashes)
{
    EXPECT_EQ(process::command::windowsLine({"git", ""}), "\"git\" \"\"");
    EXPECT_EQ(process::command::windowsLine({"git", "C:\\work tree\\"}), "\"git\" \"C:\\work tree\\\\\"");
    EXPECT_EQ(process::command::windowsLine({"git", "a\\\"b"}), "\"git\" \"a\\\\\\\"b\"");
}
TEST(CommandArguments, NormalAndPtyPreserveArgv)
{
    std::vector<std::string> args{executable.toStdString(), "--echo-argv", "", "a b", "quote\"", "tail\\", "\t\n", "日本語"};
    QByteArray expected;
    for (size_t i = 2; i < args.size(); ++i) expected += QByteArray::fromStdString(args[i]).toHex() + '\n';
    ProcessPosix normal; normal.startArguments(args, false); normal.wait();
    EXPECT_EQ(normal.get_exit_code(), 0); EXPECT_EQ(bytes(normal.stdout_bytes()), expected);
    ProcessPosixPty pty; pty.startArguments(args, "", false); pty.wait();
    EXPECT_EQ(pty.get_exit_code(), 0); EXPECT_EQ(bytes(pty.stdout_bytes()).replace("\r", ""), expected);
    normal.start(process::command::nativeLine(args), false); normal.wait();
    EXPECT_EQ(bytes(normal.stdout_bytes()), expected);
}
TEST_F(GitExecution, ResetQuotedFilenameDoesNotTouchOtherFiles)
{
    write("safe"); write("victim"); write("safe\" \"victim");
    git->resetFile("safe\" \"victim");
    EXPECT_EQ(read("safe"), "changed\n"); EXPECT_EQ(read("victim"), "changed\n");
    EXPECT_EQ(read("safe\" \"victim"), "base\n");
}
TEST_F(GitExecution, StageUnstageLiteralPaths)
{
    write("victim"); write("--all"); write("a[1].txt"); write("a1.txt"); write("safe\" \"victim"); write("a b.txt");
    git->stage("--all"); EXPECT_EQ(staged(), (QStringList{"--all"})); git->unstage("--all");
    ASSERT_TRUE(git->stage(std::vector<std::string>{"a[1].txt", "safe\" \"victim", "a b.txt"}, nullptr));
    EXPECT_EQ(staged(), (QStringList{"a b.txt", "a[1].txt", "safe\" \"victim"}));
    git->unstage(std::vector<std::string>{"a[1].txt", "safe\" \"victim", "a b.txt"}); EXPECT_TRUE(staged().isEmpty());
}
TEST_F(GitExecution, PtyStageUsesSameLiteralArguments)
{
    write("a b.txt"); write("victim"); ProcessPosixPty pty;
    ASSERT_TRUE(git->stage(std::vector<std::string>{"a b.txt"}, &pty)); pty.wait();
    EXPECT_EQ(pty.get_exit_code(), 0); EXPECT_EQ(staged(), (QStringList{"a b.txt"}));
}
TEST_F(GitExecution, EmptyConfigValueIsNotAQuery)
{
    ASSERT_TRUE(git->git("config --local user.name " + Git::quoted_text("")));
    ASSERT_TRUE(git->git("config --local user.email " + Git::quoted_text("")));
    EXPECT_EQ(direct({"config", "--get", "user.name"}), "\n");
    EXPECT_EQ(direct({"config", "--get", "user.email"}), "\n");
}
TEST_F(GitExecution, HistoryAndAiDiffHandleSpaces)
{
    EXPECT_EQ(git->log_file("a b.txt", 10).size(), 1u);
    write("a b.txt"); git->stage("a b.txt");
    auto diff = CommitMessageGenerator::make_diff(gitProgram.toStdString(), root.toStdString(), {});
    EXPECT_NE(diff.find("+changed"), std::string::npos);
    write(" leading\nname.txt", "base\n"); direct({"add", "--", " leading\nname.txt"});
    direct({"commit", "-qm", "special path"}); write(" leading\nname.txt", "special-change\n"); git->stage(" leading\nname.txt");
    diff = CommitMessageGenerator::make_diff(gitProgram.toStdString(), root.toStdString(), {});
    EXPECT_NE(diff.find("+special-change"), std::string::npos);
    EXPECT_THROW(CommitMessageGenerator::make_diff(gitProgram.toStdString(), root.toStdString(), {"invalid-revision", ""}), std::runtime_error);
}
TEST_F(GitExecution, StatusDecodesGitEscapesAndRenameArrows)
{
    for (QString const &name : {QString("quote\"x"), QString("slash\\name"), QString("tab\tname"), QString("line\nname"), QString("a -> b"), QString("日本語")}) {
        write(name);
        auto raw = direct({"status", "--porcelain", "--", name}).trimmed();
        GitFileStatus status(raw.toStdString());
        EXPECT_EQ(QString::fromStdString(status.data.path1), name);
        EXPECT_TRUE(status.data.path2.empty());
    }
    GitFileStatus rename("R  \"old -> \\\"x\" -> \"new -> \\\"x\"");
    EXPECT_EQ(rename.data.path1, "old -> \"x"); EXPECT_EQ(rename.data.path2, "new -> \"x");
}
TEST_F(GitExecution, SshKeyIsShellDataNotCode)
{
    QString ssh = root + "/fake ssh' tool";
    write("fake ssh' tool", "#!/bin/sh\nprintf '%s\\0' \"$@\" >>\"$GUITAR_TEST_SSH_ARGS\"\nexit 1\n"); QFile::setPermissions(ssh, QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner);
    QString key = root + "/key$(touch shell-marker)'"; write("key$(touch shell-marker)'");
    GitContext ctx; ctx.git_command = gitProgram.toStdString(); ctx.ssh_command = ssh.toStdString();
    Git remote(ctx, root.toStdString(), "", key.toStdString());
    qputenv("GUITAR_TEST_SSH_ARGS", (root + "/ssh-args").toUtf8());
    EXPECT_FALSE(remote.git("ls-remote ssh://example.invalid/repo"));
    qunsetenv("GUITAR_TEST_SSH_ARGS");
    EXPECT_FALSE(QFile::exists(root + "/shell-marker"));
    EXPECT_TRUE(QFile::exists(root + "/ssh-args"));
    EXPECT_TRUE(read("ssh-args").contains(key.toUtf8() + '\0'));
}
TEST_F(GitExecution, AiDiffUsesIndexAndInitialCommit)
{
    write("a b.txt", "STAGED_ONLY\n"); git->stage("a b.txt"); write("a b.txt", "UNSTAGED_PRIVATE\n");
    auto diff = CommitMessageGenerator::make_diff(gitProgram.toStdString(), root.toStdString(), {});
    EXPECT_NE(diff.find("+STAGED_ONLY"), std::string::npos);
    EXPECT_EQ(diff.find("UNSTAGED_PRIVATE"), std::string::npos);
    auto amended = CommitMessageGenerator::make_diff(gitProgram.toStdString(), root.toStdString(), {"", "HEAD"});
    EXPECT_NE(amended.find("+STAGED_ONLY"), std::string::npos);
    EXPECT_NE(amended.find("+base"), std::string::npos);
    QDir fresh(root + "/fresh"); ASSERT_TRUE(QDir().mkpath(fresh.path()));
    QProcess init; init.start(gitProgram, {"-C", fresh.path(), "init", "-q"}); ASSERT_TRUE(init.waitForFinished());
    QFile file(fresh.filePath("new.txt")); ASSERT_TRUE(file.open(QIODevice::WriteOnly)); file.write("FIRST_COMMIT\n"); file.close();
    QProcess add; add.start(gitProgram, {"-C", fresh.path(), "add", "new.txt"}); ASSERT_TRUE(add.waitForFinished());
    diff = CommitMessageGenerator::make_diff(gitProgram.toStdString(), fresh.path().toStdString(), {});
    EXPECT_NE(diff.find("FIRST_COMMIT"), std::string::npos);
}
TEST_F(GitExecution, AiDiffRejectsOversizeAndCancellation)
{
    write("large.txt", QByteArray(CommitMessageGenerator::max_diff_size + 1, 'a'));
    git->stage("large.txt");
    EXPECT_THROW(CommitMessageGenerator::make_diff(gitProgram.toStdString(), root.toStdString(), {}), std::runtime_error);
    auto cancel = std::make_shared<std::atomic_bool>(true);
    EXPECT_THROW(CommitMessageGenerator::make_diff(gitProgram.toStdString(), root.toStdString(), {}, cancel), std::runtime_error);
}
TEST(AiResponse, RequiresCompleteNonemptyMessageSchema)
{
    for (auto text : {"not json", "{}", "{\"messages\":[]}", "{\"unrelated\":[\"wrong\"]}", "{\"messages\":[42]}", "{\"messages\":[\" \"]}", "{\"messages\":[\"partial\"]"}) {
        AiResult ai; ai.d.completed = true; ai.d.content = text;
        EXPECT_TRUE(CommitMessageGenerator::parse_response({}, ai).error) << text;
    }
    AiResult ai; ai.d.completed = true; ai.d.content = R"({"messages":["Good message"]})";
    auto result = CommitMessageGenerator::parse_response({}, ai);
    EXPECT_FALSE(result.error); ASSERT_EQ(result.messages.size(), 1u); EXPECT_EQ(result.messages[0], "Good message");
}
TEST(AiWorker, ImmediateRequestAndExceptionsProduceResult)
{
    GenerateCommitMessageThread worker; QEventLoop loop; bool received = false;
    QObject::connect(&worker, &GenerateCommitMessageThread::ready, &loop, [&](auto const &result) { received = true; EXPECT_FALSE(static_cast<bool>(result)); loop.quit(); }, Qt::QueuedConnection);
    worker.start();
    worker.request({}, {}, [](auto) -> std::string { throw std::runtime_error("test preparation failed"); }, "");
    QTimer::singleShot(2000, &loop, &QEventLoop::quit); loop.exec();
    EXPECT_TRUE(received); worker.stop();
    for (int i = 0; i < 20; ++i) { worker.start(); worker.stop(); }
}
TEST(AiWorker, StopCancelsPreparation)
{
    GenerateCommitMessageThread worker; std::atomic_bool started{false}; worker.start();
    worker.request({}, {}, [&](auto token) { started.store(true); while (!token->load()) std::this_thread::sleep_for(std::chrono::milliseconds(1)); return ""; }, "");
    QElapsedTimer timer; timer.start();
    while (!started.load() && timer.elapsed() < 1000) std::this_thread::sleep_for(std::chrono::milliseconds(1));
    ASSERT_TRUE(started.load()); timer.restart(); worker.stop(); EXPECT_LT(timer.elapsed(), 500);
}
TEST(AiTransport, CancellationAndDeadlineBoundSilentServer)
{
    QTcpServer server; ASSERT_TRUE(server.listen(QHostAddress::LocalHost));
    QObject::connect(&server, &QTcpServer::newConnection, &server, [&] { auto socket = server.nextPendingConnection(); QObject::connect(socket, &QTcpSocket::readyRead, socket, [socket] { socket->readAll(); }); });
    InetClient::Request request("http://127.0.0.1:" + std::to_string(server.serverPort()) + "/");
    auto token = std::make_shared<std::atomic_bool>(false);
    QTimer::singleShot(100, &server, [token] { token->store(true); });
    QElapsedTimer timer; timer.start(); AiHttp http(token);
    EXPECT_EQ(http.get(request), -1); EXPECT_LT(timer.elapsed(), 1000);
    EXPECT_EQ(http.error(), AiHttp::Error::Cancelled);
    EXPECT_FALSE(http.error_message().isEmpty());
    EXPECT_EQ(http.get(request), -1);
    EXPECT_EQ(http.error(), AiHttp::Error::Cancelled);
    AiHttp deadline({}, 100); timer.restart(); EXPECT_EQ(deadline.get(request), -1); EXPECT_LT(timer.elapsed(), 1000);
    EXPECT_EQ(deadline.error(), AiHttp::Error::Timeout);
    EXPECT_NE(deadline.error_message(), http.error_message());
}
TEST(AiTransport, LimitsResponseAndDoesNotFollowRedirect)
{
    QTcpServer server; ASSERT_TRUE(server.listen(QHostAddress::LocalHost)); int requests = 0;
    QObject::connect(&server, &QTcpServer::newConnection, &server, [&] {
        auto socket = server.nextPendingConnection();
        QObject::connect(socket, &QTcpSocket::readyRead, socket, [socket, &requests] {
            auto input = socket->readAll(); if (!input.contains("HTTP/")) return; ++requests;
            if (input.startsWith("GET /redirect")) socket->write("HTTP/1.1 302 Found\r\nLocation: /destination\r\nContent-Length: 0\r\nConnection: close\r\n\r\n");
            else socket->write("HTTP/1.1 200 OK\r\nContent-Length: 4194305\r\nConnection: close\r\n\r\n" + QByteArray(4194305, 'x'));
            socket->disconnectFromHost();
        });
    });
    auto base = "http://127.0.0.1:" + std::to_string(server.serverPort()); AiHttp http;
    EXPECT_EQ(http.get(InetClient::Request(base + "/redirect")), 302); EXPECT_EQ(requests, 1);
    EXPECT_EQ(http.get(InetClient::Request(base + "/large")), -1); EXPECT_EQ(http.content_length(), 0u);
    EXPECT_EQ(http.error(), AiHttp::Error::ResponseTooLarge);
    EXPECT_EQ(http.get(InetClient::Request(base + "/redirect")), 302);
    EXPECT_EQ(http.error(), AiHttp::Error::None);
    EXPECT_TRUE(http.error_message().isEmpty());
}
TEST(AiTransport, ConnectionFailureDoesNotDiscloseRequest)
{
    QTcpServer server;
    ASSERT_TRUE(server.listen(QHostAddress::LocalHost));
    const auto url = "http://127.0.0.1:" + std::to_string(server.serverPort()) + "/?key=DUMMY_SECRET";
    server.close();
    AiHttp http({}, 2000);
    EXPECT_EQ(http.get(InetClient::Request(url)), -1);
    EXPECT_EQ(http.error(), AiHttp::Error::Network);
    EXPECT_EQ(http.network_error(), QNetworkReply::ConnectionRefusedError);
    EXPECT_FALSE(http.error_message().isEmpty());
    EXPECT_FALSE(http.error_message().contains("DUMMY_SECRET"));
    EXPECT_EQ(http.get(InetClient::Request("file:///invalid")), -1);
    EXPECT_EQ(http.error(), AiHttp::Error::InvalidUrl);
    EXPECT_EQ(http.network_error(), QNetworkReply::NoError);
}
TEST(AiTransport, TimeoutSettingRoundTrip)
{
    QTemporaryDir dir;
    ASSERT_TRUE(dir.isValid());
    const auto path = global->config_file_path;
    const auto backend = global->vault_backend_kind;
    auto restore = qScopeGuard([&] { global->config_file_path = path; global->vault_backend_kind = backend; });
    global->config_file_path = dir.filePath("test.ini");
    auto settings = ApplicationSettings::loadSettings();
    EXPECT_EQ(settings.ai_timeout_seconds, 120);
    SettingAiForm form;
    form.reset(nullptr, &settings);
    form.exchange(false);
    auto *timeout = form.findChild<QSpinBox *>("spinBox_timeout");
    ASSERT_NE(timeout, nullptr);
    EXPECT_EQ(timeout->value(), 120);
    timeout->setValue(600);
    EXPECT_EQ(settings.ai_timeout_seconds, 120);
    form.exchange(true);
    settings.saveSettings();
    EXPECT_EQ(ApplicationSettings::loadSettings().ai_timeout_seconds, 600);
    for (auto invalid : {"0", "-1", "86401", "99999999999", "invalid"}) {
        QSettings(global->config_file_path, QSettings::IniFormat).setValue("AI/RequestTimeoutSeconds", invalid);
        EXPECT_EQ(ApplicationSettings::loadSettings().ai_timeout_seconds, 120);
    }
}
TEST(AiDialog, MissingModelAndDeletedDefaultAreDeterministic)
{
    QTemporaryDir directory; ASSERT_TRUE(directory.isValid());
    auto oldSecret = global->app_secret_config_dir; auto oldConfig = global->config_file_path;
    struct Restore { QString secret, config; ~Restore() { global->app_secret_config_dir = secret; global->config_file_path = config; } } restore{oldSecret, oldConfig};
    global->app_secret_config_dir = directory.path(); global->config_file_path = directory.filePath("settings.ini");
    {
        GenerateCommitMessageDialog dialog(nullptr);
        auto combo = dialog.findChild<QComboBox *>("comboBox_ai_models"); ASSERT_NE(combo, nullptr); EXPECT_EQ(combo->currentIndex(), -1);
        auto button = dialog.findChild<QPushButton *>("pushButton_regenerate"); ASSERT_NE(button, nullptr);
        EXPECT_FALSE(dialog.generate()); EXPECT_TRUE(button->isEnabled()); EXPECT_EQ(QApplication::overrideCursor(), nullptr);
    }
    GenerativeAI::ModelConf conf; conf.guid = "present-model"; conf.name = "Test model";
    conf.model = GenerativeAI::Model(GenerativeAI::ProviderID::OpenAI_chat_completions, "test-model");
    GenerativeAI::ModelConf::save(nullptr, global->aimodels_json_path().toStdString().c_str(), {conf});
    { QSettings settings(global->config_file_path, QSettings::IniFormat); settings.setValue("AI/DefaultModelGUID", "deleted-model"); }
    GenerateCommitMessageDialog dialog(nullptr); auto combo = dialog.findChild<QComboBox *>("comboBox_ai_models");
    ASSERT_NE(combo, nullptr); EXPECT_EQ(combo->currentIndex(), 0); EXPECT_EQ(combo->currentText(), "Test model");
}

TEST(AiDialog, CommitMessageGenerationDisplaysInputError)
{
    using namespace GenerativeAI;
    Model model(ProviderID::Custom, "dummy");
    model.set_endpoint_url("http://127.0.0.1:/v1/chat/completions?key=DUMMY_SECRET");
    GenerateCommitMessageThread worker;
    GenerateCommitMessageDialog dialog(nullptr);
    QEventLoop loop;
    bool finished = false;
    QObject::connect(&worker, &GenerateCommitMessageThread::ready, &dialog, [&](const GeneratedCommitMessage &result) {
        EXPECT_TRUE(QMetaObject::invokeMethod(&dialog, "onReady", Q_ARG(GeneratedCommitMessage, result)));
        finished = true;
        loop.quit();
    }, Qt::QueuedConnection);
    QString message;
    QTimer dismiss;
    QObject::connect(&dismiss, &QTimer::timeout, &dialog, [&] {
        if (auto *warning = qobject_cast<QMessageBox *>(QApplication::activeModalWidget())) {
            message = warning->text();
            warning->accept();
        }
    });
    dismiss.start(10);
    QTimer::singleShot(2000, &loop, &QEventLoop::quit);
    worker.start();
    worker.request(model, {"DUMMY_SECRET"}, [](auto) { return "synthetic diff"; }, {});
    loop.exec();
    worker.stop();
    EXPECT_TRUE(finished);
    EXPECT_TRUE(message.contains("1 to 65535")) << message.toStdString();
    EXPECT_FALSE(message.contains("DUMMY_SECRET"));
}

TEST(AiTransport, SuccessfulLocalCompletionDoesNotLogSecretsOrDiff)
{
    QTcpServer server; ASSERT_TRUE(server.listen(QHostAddress::LocalHost)); QByteArray received;
    QObject::connect(&server, &QTcpServer::newConnection, &server, [&] {
        auto socket = server.nextPendingConnection();
        QObject::connect(socket, &QTcpSocket::readyRead, socket, [&, socket] {
            received += socket->readAll();
            if (!received.contains("DUMMY_DIFF_SENTINEL")) return;
            QByteArray body = R"({"object":"chat.completion","choices":[{"message":{"role":"assistant","content":"{\"messages\":[\"Local summary\"]}"},"finish_reason":"stop"}]})";
            socket->write("HTTP/1.1 200 OK\r\nContent-Type: application/json\r\nContent-Length: " + QByteArray::number(body.size()) + "\r\nConnection: close\r\n\r\n" + body);
            socket->disconnectFromHost();
        });
    });
    QTemporaryDir logs; QString path = logs.filePath("ai.log"); Logger::start(); Logger::open(path.toStdString());
    GenerativeAI::Model model(GenerativeAI::ProviderID::OpenAI_chat_completions, "test-model");
    model.endpoint_url_ = "http://127.0.0.1:" + std::to_string(server.serverPort()) + "/v1/chat/completions";
    AiApiBridge bridge(model, {"DUMMY_KEY_SENTINEL"});
    auto result = CommitMessageGenerator::parse_response(model, bridge.request("DUMMY_DIFF_SENTINEL", ""));
    Logger::stop();
    EXPECT_FALSE(result.error); ASSERT_EQ(result.messages.size(), 1u); EXPECT_EQ(result.messages[0], "Local summary");
    EXPECT_TRUE(received.contains("DUMMY_KEY_SENTINEL"));
    QFile file(path); ASSERT_TRUE(file.open(QIODevice::ReadOnly)); auto contents = file.readAll();
    EXPECT_FALSE(contents.contains("DUMMY_KEY_SENTINEL")); EXPECT_FALSE(contents.contains("DUMMY_DIFF_SENTINEL"));
}

TEST_F(GitExecution, BatchCommitsPreserveRawParserSemanticsAndOrder)
{
    write("commit-message", "Subject #parent:literal\n\nBody with tabs\tand UTF-8 日本語\n\nAnother paragraph\n");
    direct({"commit", "--allow-empty", "-F", root + "/commit-message"});
    auto ids = git->rev_list_all({}, 100);
    auto result = git->readCommits(ids); ASSERT_TRUE(result); ASSERT_EQ(result->size(), ids.size());
    for (size_t i = 0; i < ids.size(); ++i) {
        auto raw = direct({"cat-file", "-p", QString::fromStdString(ids[i].toString())});
        auto expected = Git::parseCommit(std::vector<char>(raw.begin(), raw.end())); ASSERT_TRUE(expected);
        auto const &actual = (*result)[i];
        EXPECT_EQ(actual.commit_id, ids[i]); EXPECT_EQ(actual.tree, expected->tree);
        EXPECT_EQ(actual.parent_ids, expected->parent_ids); EXPECT_EQ(actual.message, expected->message);
        EXPECT_EQ(actual.author, expected->author); EXPECT_EQ(actual.email, expected->email);
        EXPECT_EQ(actual.commit_date.toSecsSinceEpoch(), expected->commit_date.toSecsSinceEpoch()); EXPECT_EQ(actual.gpgsig, expected->gpgsig);
    }
    std::reverse(ids.begin(), ids.end()); result = git->readCommits(ids); ASSERT_TRUE(result);
    for (size_t i = 0; i < ids.size(); ++i) EXPECT_EQ((*result)[i].commit_id, ids[i]);
}
TEST_F(GitExecution, BatchCommitsPreserveMergeParentsAndSignaturePayload)
{
    auto head = direct({"rev-parse", "HEAD"}).trimmed();
    auto tree = direct({"rev-parse", "HEAD^{tree}"}).trimmed();
    QByteArray raw = "tree " + tree + "\nparent " + head + "\nparent " + head +
        "\nauthor Test <test@example.invalid> 1700000000 +0900\ncommitter Test <test@example.invalid> 1700000001 +0900\n"
        "gpgsig -----BEGIN PGP SIGNATURE-----\n synthetic test payload\n -----END PGP SIGNATURE-----\n"
        "\nMerge subject #literal\n\nMultiline body\n";
    write("raw-commit", raw);
    auto id = direct({"hash-object", "-w", "-t", "commit", root + "/raw-commit"}).trimmed();
    auto result = git->readCommits({GitHash(id.toStdString())}); ASSERT_TRUE(result); ASSERT_EQ(result->size(), 1u);
    auto expected = Git::parseCommit(std::vector<char>(raw.begin(), raw.end())); ASSERT_TRUE(expected);
    EXPECT_EQ((*result)[0].parent_ids, expected->parent_ids); EXPECT_EQ((*result)[0].parent_ids.size(), 2u);
    EXPECT_TRUE((*result)[0].has_gpgsig); EXPECT_EQ((*result)[0].gpgsig, expected->gpgsig);
    EXPECT_EQ((*result)[0].message, expected->message);
}
TEST_F(GitExecution, BatchCommitsDrainLargeOutputAcrossRequestWindows)
{
    write("message", QByteArray(128 * 1024, 'x') + "\n");
    direct({"commit", "--allow-empty", "-F", root + "/message"});
    auto id = git->rev_parse("HEAD"); std::vector<GitHash> ids(150, id);
    auto result = git->readCommits(ids); ASSERT_TRUE(result); ASSERT_EQ(result->size(), ids.size());
    EXPECT_EQ((*result)[0].message.size(), (*result)[149].message.size());
    EXPECT_GE((*result)[149].message.size(), 128 * 1024u);
}
TEST_F(GitExecution, BatchCommitsRejectMissingObjectsAndNoncommits)
{
    auto empty = git->readCommits({}); ASSERT_TRUE(empty); EXPECT_TRUE(empty->empty());
    EXPECT_FALSE(git->readCommits({GitHash("1111111111111111111111111111111111111111")}));
    auto tree = direct({"rev-parse", "HEAD^{tree}"}).trimmed();
    EXPECT_FALSE(git->readCommits({GitHash(tree.toStdString())}));
    EXPECT_FALSE(git->readCommits({GitHash()}));
}
TEST_F(GitExecution, BatchCommitsRejectMalformedFramingAndNonzeroExit)
{
    auto head = git->rev_parse("HEAD"); auto id = QByteArray::fromStdString(head.toString());
    auto raw = direct({"cat-file", "-p", QString::fromLatin1(id)});
    std::vector<QByteArray> responses = {
        id + " commit -1\n", id + " commit 9999999999999999999999\n",
        id + " commit 16777217\n", id + " commit 9\nshort", id + " missing\n",
        QByteArray(200, 'x') + '\n', QByteArray(40, '1') + " commit 0\n\n",
        id + " commit " + QByteArray::number(raw.size()) + '\n' + raw + "!"
    };
    for (auto const &response : responses) {
        write("response", response);
        write("fake-git", "#!/bin/sh\ncat response\n");
        ASSERT_TRUE(QFile::setPermissions(root + "/fake-git", QFile::ReadOwner | QFile::WriteOwner | QFile::ExeOwner));
        GitContext context; context.git_command = (root + "/fake-git").toStdString();
        Git fake(context, root.toStdString(), "", ""); EXPECT_FALSE(fake.readCommits({head}));
    }
    write("response", id + " commit " + QByteArray::number(raw.size()) + '\n' + raw + '\n');
    write("fake-git", "#!/bin/sh\ncat response\nexit 1\n");
    GitContext context; context.git_command = (root + "/fake-git").toStdString();
    Git fake(context, root.toStdString(), "", ""); EXPECT_FALSE(fake.readCommits({head}));
}
TEST_F(GitExecution, HistoryStateTracksAllRefsAndSymbolicHead)
{
    auto original = git->historyState(); ASSERT_TRUE(original); EXPECT_EQ(original, git->historyState());
    auto head = direct({"rev-parse", "HEAD"}).trimmed();
    direct({"tag", "new-tag"}); EXPECT_NE(original, git->historyState());
    direct({"tag", "-d", "new-tag"}); EXPECT_EQ(original, git->historyState());
    direct({"update-ref", "refs/remotes/example/topic", QString::fromLatin1(head)}); EXPECT_NE(original, git->historyState());
    direct({"update-ref", "-d", "refs/remotes/example/topic"}); EXPECT_EQ(original, git->historyState());
    direct({"switch", "-c", "same-commit"}); EXPECT_NE(original, git->historyState());
    auto attached = git->historyState(); direct({"checkout", "--detach"}); EXPECT_NE(attached, git->historyState());
}
TEST_F(GitExecution, HistoryStateDetectsShallowBoundaryChanges)
{
    auto original = git->historyState(); ASSERT_TRUE(original);
    auto head = direct({"rev-parse", "HEAD"}); write(".git/shallow", head);
    auto shallow = git->historyState(); ASSERT_TRUE(shallow); EXPECT_NE(original, shallow);
    ASSERT_TRUE(QFile::remove(root + "/.git/shallow")); EXPECT_EQ(original, git->historyState());
}
TEST_F(GitExecution, LocalFetchNoChangeNewRefAndPruneSnapshots)
{
    auto remote = root + "/remote.git"; direct({"init", "--bare", "-q", remote});
    direct({"remote", "add", "origin", remote}); direct({"push", "origin", "HEAD:refs/heads/main"});
    auto before = git->historyState(); ASSERT_TRUE(before);
    ASSERT_TRUE(git->fetch(nullptr, false)); EXPECT_EQ(before, git->historyState());
    auto head = direct({"rev-parse", "HEAD"}).trimmed();
    direct({"--git-dir=" + remote, "update-ref", "refs/heads/new-topic", QString::fromLatin1(head)});
    ASSERT_TRUE(git->fetch(nullptr, false)); auto added = git->historyState(); EXPECT_NE(before, added);
    direct({"--git-dir=" + remote, "update-ref", "-d", "refs/heads/new-topic"});
    ASSERT_TRUE(git->fetch(nullptr, true)); EXPECT_EQ(before, git->historyState());
}
// Isolate hang-prone lifecycle tests: timeout kills and reaps the child;
// no detached thread may continue borrowing stack objects in the parent.
static bool runShutdownChild(char const *filter, int timeout)
{
    if (qEnvironmentVariableIsSet("GUITAR_SHUTDOWN_CHILD")) return false;
    QProcess process;
    auto env = QProcessEnvironment::systemEnvironment(); env.insert("GUITAR_SHUTDOWN_CHILD", "1");
    process.setProcessEnvironment(env);
    process.start(executable, {QString("--gtest_filter=") + filter});
    if (!process.waitForStarted(10000)) { ADD_FAILURE() << "child failed to start"; return true; }
    if (!process.waitForFinished(timeout)) {
        process.kill(); process.waitForFinished(5000);
        ADD_FAILURE() << "shutdown test timed out: " << filter;
    } else {
        EXPECT_EQ(process.exitStatus(), QProcess::NormalExit);
        EXPECT_EQ(process.exitCode(), 0) << process.readAllStandardOutput().constData() << process.readAllStandardError().constData();
    }
    return true;
}
TEST(ThreadShutdown, GitProcessThreadRunsRequestsQueuedWhileBusy)
{
    if (runShutdownChild("ThreadShutdown.GitProcessThreadRunsRequestsQueuedWhileBusy", 10000)) return;
    GitProcessThread worker; worker.start();
    std::mutex mutex; std::condition_variable cv; std::vector<int> ran; bool release = false;
    auto make = [&](int n, bool block) {
        GitCommandRunner r;
        r.d.run = [&, n, block](GitCommandRunner &) {
            std::unique_lock lock(mutex);
            if (block) cv.wait(lock, [&]{ return release; });
            ran.push_back(n); cv.notify_all();
        };
        return r;
    };
    worker.request(make(1, true));
    worker.request(make(2, false)); worker.request(make(3, false));
    auto canceled = worker.request(make(4, false)); worker.cancel(canceled);
    { std::lock_guard lock(mutex); release = true; } cv.notify_all();
    {
        std::unique_lock lock(mutex);
        EXPECT_TRUE(cv.wait_for(lock, std::chrono::seconds(5), [&]{ return ran.size() >= 3; }))
            << "requests queued while another request ran were never executed";
        EXPECT_EQ(ran, (std::vector<int>{1, 2, 3}));
    }
    worker.stop();
}
TEST(ThreadShutdown, GitProcessThreadCancelOfRunningRequestKeepsQueue)
{
    if (runShutdownChild("ThreadShutdown.GitProcessThreadCancelOfRunningRequestKeepsQueue", 10000)) return;
    GitProcessThread worker; worker.start();
    std::mutex mutex; std::condition_variable cv; std::vector<int> ran; bool started = false, release = false;
    GitCommandRunner first;
    first.d.run = [&](GitCommandRunner &) {
        std::unique_lock lock(mutex); started = true; cv.notify_all();
        cv.wait(lock, [&]{ return release; }); ran.push_back(1);
    };
    auto id = worker.request(std::move(first));
    { std::unique_lock lock(mutex); ASSERT_TRUE(cv.wait_for(lock, std::chrono::seconds(5), [&]{ return started; })); }
    worker.cancel(id);
    GitCommandRunner second;
    second.d.run = [&](GitCommandRunner &) { std::lock_guard lock(mutex); ran.push_back(2); cv.notify_all(); };
    worker.request(std::move(second));
    { std::lock_guard lock(mutex); release = true; } cv.notify_all();
    {
        std::unique_lock lock(mutex);
        EXPECT_TRUE(cv.wait_for(lock, std::chrono::seconds(5), [&]{ return ran.size() == 2; }));
        EXPECT_EQ(ran, (std::vector<int>{1, 2}));
    }
    worker.stop();
}
TEST(ThreadShutdown, RepeatedStartStopDoesNotHang)
{
    if (runShutdownChild("ThreadShutdown.RepeatedStartStopDoesNotHang", 65000)) return;
    QTemporaryDir dir; ASSERT_TRUE(dir.isValid());
    std::string log = (dir.path() + "/log.txt").toStdString();
    [&]{
        for (int i = 0; i < 3000; i++) {
            Logger::open(log); Logger::start();
            if (i % 3 == 0) logprint(LOG_DEFAULT, "message");
            Logger::stop();
        }
    }();
    {
        // Paused with queued items, the writer must sleep rather than spin.
        Logger::open(log); Logger::start(); Logger::pause(true);
        logprint(LOG_DEFAULT, "queued before measuring");
        QThread::msleep(50);
        std::clock_t before = std::clock();
        QThread::msleep(500);
        double cpu = double(std::clock() - before) / CLOCKS_PER_SEC;
        EXPECT_LT(cpu, 0.2) << "paused logger consumed CPU while idle";
        Logger::stop();
    }
    [&]{
        Logger::open(log); Logger::start(); Logger::pause(true);
        for (int i = 0; i < 10; i++) logprint(LOG_DEFAULT, "queued while paused");
        Logger::stop();
    }();
    QFile f(QString::fromStdString(log)); ASSERT_TRUE(f.open(QIODevice::ReadOnly));
    EXPECT_TRUE(f.readAll().contains("queued while paused"));
    [&]{
        AvatarLoader loader;
        for (int i = 0; i < 3000; i++) { loader.start(nullptr); loader.stop(); }
    }();
}
TEST(ThreadShutdown, AsyncPtyQueuePreservesOutputAndCompletionOwnership)
{
    if (runShutdownChild("ThreadShutdown.AsyncPtyQueuePreservesOutputAndCompletionOwnership", 10000)) return;
    QObject receiver; ProcessPosixPty pty; GitProcessThread worker; worker.start();
    std::promise<void> started; std::vector<int> callbacks; std::vector<std::string> outputs;
    auto make = [&](int number) {
        GitCommandRunner request; request.d.pty = &pty; request.d.wait_for_completion = true;
        request.d.run = [&, number](GitCommandRunner &request) {
            auto id = request.d.request_id;
            pty.set_completion_callback([&, number, id](bool, std::shared_ptr<void>) {
                QMetaObject::invokeMethod(&receiver, [&, number, id] {
                    pty.wait(); // GUI completion owns reaping before advancing.
                    callbacks.push_back(number); outputs.push_back(pty.get_message());
                    worker.complete(id);
                }, Qt::QueuedConnection);
            }, {});
            pty.clear_message();
            pty.startArguments({"/bin/sh", "-c", number == 1 ? "sleep 0.1; echo first" : "echo second"}, "", true);
            if (number == 1) started.set_value();
        };
        return request;
    };
    worker.request(make(1));
    ASSERT_EQ(started.get_future().wait_for(std::chrono::seconds(2)), std::future_status::ready);
    worker.request(make(2));
    ASSERT_TRUE(worker.wait()); worker.stop();
    EXPECT_EQ(callbacks, (std::vector<int>{1, 2}));
    ASSERT_EQ(outputs.size(), 2u);
    EXPECT_NE(outputs[0].find("first"), std::string::npos); EXPECT_EQ(outputs[0].find("second"), std::string::npos);
    EXPECT_NE(outputs[1].find("second"), std::string::npos); EXPECT_EQ(outputs[1].find("first"), std::string::npos);
}
TEST(ThreadShutdown, CanceledAsyncRequestStillOwnsItsCompletion)
{
    if (runShutdownChild("ThreadShutdown.CanceledAsyncRequestStillOwnsItsCompletion", 10000)) return;
    GitProcessThread worker; worker.start(); std::promise<void> started, second;
    GitCommandRunner first; first.d.wait_for_completion = true;
    first.d.run = [&](GitCommandRunner &) { started.set_value(); };
    auto id = worker.request(std::move(first));
    ASSERT_EQ(started.get_future().wait_for(std::chrono::seconds(2)), std::future_status::ready);
    worker.cancel(id);
    GitCommandRunner next; next.d.run = [&](GitCommandRunner &) { second.set_value(); };
    auto second_id = worker.request(std::move(next)); auto done = second.get_future();
    worker.complete(second_id); // A queued request cannot acknowledge the active one.
    EXPECT_EQ(done.wait_for(std::chrono::milliseconds(50)), std::future_status::timeout);
    worker.complete(id);
    EXPECT_EQ(done.wait_for(std::chrono::seconds(2)), std::future_status::ready);
    worker.stop();
}
TEST(ThreadShutdown, StopReleasesAsyncWaitAndDiscardsPendingRequests)
{
    if (runShutdownChild("ThreadShutdown.StopReleasesAsyncWaitAndDiscardsPendingRequests", 10000)) return;
    GitProcessThread worker; worker.start(); std::promise<void> started; std::atomic<int> ran = 0;
    GitCommandRunner first; first.d.wait_for_completion = true;
    first.d.run = [&](GitCommandRunner &) { started.set_value(); };
    auto id = worker.request(std::move(first));
    ASSERT_EQ(started.get_future().wait_for(std::chrono::seconds(2)), std::future_status::ready);
    GitCommandRunner next; next.d.run = [&](GitCommandRunner &) { ++ran; };
    worker.request(std::move(next)); worker.stop();
    worker.start(); worker.complete(id); EXPECT_TRUE(worker.wait()); worker.stop();
    EXPECT_EQ(ran, 0);
}
TEST(TerminalOpen, DirectoryAndKeyAreNotShellInterpreted)
{
    QTemporaryDir base; ASSERT_TRUE(base.isValid());
    QString dir = base.path() + "/repo $(touch injected-dir) `touch injected-tick` %2";
    ASSERT_TRUE(QDir().mkpath(dir));
    QString out = base.path() + "/out.txt";
    QString key = base.path() + "/key '; touch injected-key; ' $(id)";
    auto saved = global->appsettings;
    global->appsettings.ssh_command = "ssh";
    global->appsettings.terminal_command = QString(
        "/bin/sh -c 'pwd > \"$0\"; eval \"set -- $GIT_SSH_COMMAND\"; printf \"%s\\n\" \"$@\" >> \"$0\"' '%1'").arg(out);
    Terminal::open(dir, key);
    global->appsettings = saved;
    QElapsedTimer t; t.start();
    while (!QFileInfo(out).exists() || QFileInfo(out).size() == 0) {
        ASSERT_LT(t.elapsed(), 10000) << "terminal command did not run";
        QThread::msleep(20);
    }
    QThread::msleep(200);
    QFile f(out); ASSERT_TRUE(f.open(QIODevice::ReadOnly));
    QStringList lines = QString::fromUtf8(f.readAll()).split('\n', Qt::SkipEmptyParts);
    ASSERT_EQ(lines.size(), 4) << lines.join(" | ").toStdString();
    EXPECT_EQ(QFileInfo(lines[0]).canonicalFilePath(), QFileInfo(dir).canonicalFilePath());
    EXPECT_EQ(lines[1], "ssh"); EXPECT_EQ(lines[2], "-i"); EXPECT_EQ(lines[3], key);
    for (QString const &name : {"injected-dir", "injected-tick", "injected-key"}) {
        EXPECT_FALSE(QFileInfo::exists(base.path() + "/" + name)) << name.toStdString();
        EXPECT_FALSE(QFileInfo::exists(dir + "/" + name)) << name.toStdString();
        EXPECT_FALSE(QFileInfo::exists(QDir::currentPath() + "/" + name)) << name.toStdString();
    }
}
namespace {
// A private configuration and real MainWindow exercise the displayed model,
// rather than only checking the Git commands used to rebuild it.
class RefreshTestWindow {
    ApplicationSettings saved_settings = global->appsettings;
    ThemePtr saved_theme = global->theme;
    std::shared_ptr<IncrementalSearch> saved_search = global->incremental_search;
    QString saved_directory = global->app_app_config_dir;
    QString saved_config = global->config_file_path;
    MainWindow *saved_mainwindow = global->mainwindow;
    QTemporaryDir configuration;
public:
    std::unique_ptr<MainWindow> window;
    RefreshTestWindow(QString const &program, QString const &repository) {
        EXPECT_TRUE(configuration.isValid());
        global->appsettings = ApplicationSettings::defaultSettings();
        global->appsettings.git_command = program;
        global->appsettings.automatically_fetch_when_opening_the_repository = false;
        global->appsettings.remember_and_restore_window_position = false;
        global->appsettings.get_avatar_icon_from_network_enabled = false;
        global->app_app_config_dir = configuration.path();
        global->config_file_path = configuration.filePath("Guitar.ini");
        global->theme = createLightTheme();
        global->incremental_search = loadPlugin<IncrementalSearch, IncrementalSearchInterface>("incrementalsearchplugin");
        EXPECT_NE(global->incremental_search, nullptr);
        qRegisterMetaType<LogData>("LogData");
        qRegisterMetaType<PtyProcessCompleted>("PtyProcessCompleted");
        qRegisterMetaType<GitCommandRunner>("GitCommandRunner");
        window = std::make_unique<MainWindow>();
        window->autoOpenRepository(repository, false);
        window->show();
        QApplication::processEvents();
    }
    ~RefreshTestWindow() {
        window.reset();
        global->mainwindow = saved_mainwindow;
        global->appsettings = saved_settings;
        global->theme = saved_theme;
        global->incremental_search = saved_search;
        global->app_app_config_dir = saved_directory;
        global->config_file_path = saved_config;
    }
    GitHash head() const {
        auto data = window->currentRepositoryData();
        for (auto const &[row, labels] : data->label_map)
            for (auto const &label : labels)
                if (label.kind == BranchLabel::Head) return data->commit_log.at(row).commit_id;
        return {};
    }
    GitHash selectedCommit() const {
        QApplication::processEvents();
        auto item = window->currentCommitItem();
        EXPECT_NE(item, nullptr);
        return item ? item->commit_id : GitHash{};
    }
    bool hasTag(std::string const &name) const {
        for (auto const &[id, tags] : window->currentRepositoryData()->tag_map)
            for (auto const &tag : tags) if (tag.name == name) return true;
        return false;
    }
    static bool waitFor(std::function<bool()> const &predicate) {
        QElapsedTimer timer; timer.start();
        do {
            QApplication::processEvents();
            if (predicate()) return true;
            QThread::msleep(10);
        } while (timer.elapsed() < 10000);
        return false;
    }
};

struct RestoreCurrentDirectory {
    QString path = QDir::currentPath();
    ~RestoreCurrentDirectory() { QDir::setCurrent(path); }
};

QRadioButton *ignoreChoice(EditGitIgnoreDialog &dialog, QString const &pattern)
{
    for (auto button : dialog.findChildren<QRadioButton *>())
        if (!button->isHidden() && button->text() == pattern) return button;
    return nullptr;
}

struct DismissMessageBoxes {
    QTimer timer;
    int count = 0;
    DismissMessageBoxes() {
        QObject::connect(&timer, &QTimer::timeout, [&] {
            for (auto widget : QApplication::topLevelWidgets()) {
                auto box = qobject_cast<QMessageBox *>(widget);
                if (box && box->isVisible()) { ++count; box->accept(); }
            }
        });
        timer.start(10);
    }
};
}
TEST_F(GitExecution, IgnoreDialogFindsAncestorsFromAnotherDirectoryForMissingFile)
{
    if (runShutdownChild("GitExecution.IgnoreDialogFindsAncestorsFromAnotherDirectoryForMissingFile", 20000)) return;
    ASSERT_TRUE(QDir().mkpath(root + "/sub/deep"));
    write(".gitignore", ""); write("sub/.gitignore", ""); write("sub/deep/.gitignore", "");
    RestoreCurrentDirectory restore;
    RefreshTestWindow ui(gitProgram, root);
    QTemporaryDir launcher; ASSERT_TRUE(launcher.isValid()); ASSERT_TRUE(QDir::setCurrent(launcher.path()));
    EditGitIgnoreDialog dialog(ui.window.get(), {"sub/deep/missing.log"});
    auto combo = dialog.findChild<QComboBox *>("comboBox_file"); ASSERT_NE(combo, nullptr);
    ASSERT_EQ(combo->count(), 3);
    EXPECT_EQ(combo->itemText(0), root + "/.gitignore");
    EXPECT_EQ(combo->itemText(1), root + "/sub/.gitignore");
    EXPECT_EQ(combo->itemText(2), root + "/sub/deep/.gitignore");
    EXPECT_EQ(dialog.files().join('\n'), "/sub/deep/missing.log");
    combo->setCurrentIndex(1); EXPECT_EQ(dialog.files().join('\n'), "/deep/missing.log");
    auto directory = ignoreChoice(dialog, "/deep/"); ASSERT_NE(directory, nullptr);
    directory->click(); EXPECT_EQ(dialog.files().join('\n'), "/deep/");
    combo->setCurrentIndex(2);
    EXPECT_TRUE(directory->isHidden()); EXPECT_EQ(dialog.files().join('\n'), "/missing.log");
}
TEST_F(GitExecution, IgnoreDialogProvidesCreationTargetWithoutExistingIgnoreFiles)
{
    if (runShutdownChild("GitExecution.IgnoreDialogProvidesCreationTargetWithoutExistingIgnoreFiles", 20000)) return;
    write("new.log");
    RefreshTestWindow ui(gitProgram, root);
    EditGitIgnoreDialog dialog(ui.window.get(), {"new.log"});
    EXPECT_EQ(dialog.gitignorePath(), root + "/.gitignore");
    EXPECT_EQ(dialog.files().join('\n'), "/new.log");
    auto extension = dialog.findChild<QRadioButton *>("radioButton_2"); ASSERT_NE(extension, nullptr);
    extension->click(); EXPECT_EQ(dialog.files().join('\n'), "*.log");
    dialog.accept(); ASSERT_EQ(dialog.result(), QDialog::Accepted);
    EXPECT_EQ(direct({"check-ignore", "--", "new.log"}).trimmed(), "new.log");
}
TEST_F(GitExecution, IgnoreDialogKeepsSymlinkedRepositoryAndFileInsideLexicalRoot)
{
    if (runShutdownChild("GitExecution.IgnoreDialogKeepsSymlinkedRepositoryAndFileInsideLexicalRoot", 20000)) return;
    auto real = root + "/real", alias = root + "/alias";
    direct({"clone", "-q", root, real});
    ASSERT_TRUE(QDir().mkpath(real + "/sub"));
    write(".gitignore", ""); write("real/.gitignore", ""); write("real/sub/.gitignore", "");
    write("external.log");
    ASSERT_TRUE(QFile::link(real, alias));
    ASSERT_TRUE(QFile::link(root + "/external.log", real + "/sub/test.log"));
    RestoreCurrentDirectory restore;
    RefreshTestWindow ui(gitProgram, alias);
    ASSERT_TRUE(QDir::setCurrent(alias));
    EditGitIgnoreDialog dialog(ui.window.get(), {"sub/test.log"});
    auto combo = dialog.findChild<QComboBox *>("comboBox_file"); ASSERT_NE(combo, nullptr);
    ASSERT_EQ(combo->count(), 2);
    EXPECT_EQ(combo->itemText(0), alias + "/.gitignore");
    EXPECT_EQ(combo->itemText(1), alias + "/sub/.gitignore");
    EXPECT_EQ(dialog.files().join('\n'), "/sub/test.log");
    combo->setCurrentIndex(1); EXPECT_EQ(dialog.files().join('\n'), "/test.log");
}
TEST_F(GitExecution, IgnoreDialogFilePatternsMatchOnlyTheSelectedLiteralPath)
{
    if (runShutdownChild("GitExecution.IgnoreDialogFilePatternsMatchOnlyTheSelectedLiteralPath", 20000)) return;
    ASSERT_TRUE(QDir().mkpath(root + "/sub/keep")); write("sub/.gitignore", "");
    RefreshTestWindow ui(gitProgram, root);
    for (QString const &name : {QString("test.log"), QString::fromUtf8("日本語 [1]*?.log"), QString("back\\slash.log"), QString("trailing ")}) {
        QString selected = "sub/" + name, descendant = "sub/keep/" + name;
        write(selected); write(descendant); write("sub/lookalike.log");
        EditGitIgnoreDialog dialog(ui.window.get(), {selected});
        auto combo = dialog.findChild<QComboBox *>("comboBox_file"); ASSERT_NE(combo, nullptr);
        combo->setCurrentText(root + "/sub/.gitignore");
        QFile file(dialog.gitignorePath()); ASSERT_TRUE(file.open(QIODevice::WriteOnly));
        auto pattern = dialog.files().join('\n').toUtf8() + '\n'; ASSERT_EQ(file.write(pattern), pattern.size()); file.close();
        QProcess process;
        process.start(gitProgram, {"-C", root, "check-ignore", "--no-index", "-z", "--stdin"});
        ASSERT_TRUE(process.waitForStarted());
        process.write(selected.toUtf8() + '\0' + descendant.toUtf8() + '\0' + "sub/lookalike.log" + '\0');
        process.closeWriteChannel(); ASSERT_TRUE(process.waitForFinished(10000));
        ASSERT_EQ(process.exitCode(), 0) << process.readAllStandardError().constData();
        EXPECT_EQ(process.readAllStandardOutput(), selected.toUtf8() + '\0') << name.toStdString();
    }
}
TEST_F(GitExecution, IgnoreDialogDirectoryPatternDoesNotMatchDeeperNamesakes)
{
    if (runShutdownChild("GitExecution.IgnoreDialogDirectoryPatternDoesNotMatchDeeperNamesakes", 20000)) return;
    ASSERT_TRUE(QDir().mkpath(root + "/sub/deep")); ASSERT_TRUE(QDir().mkpath(root + "/sub/keep/deep"));
    write("sub/.gitignore", ""); write("sub/deep/test.log"); write("sub/keep/deep/test.log");
    RefreshTestWindow ui(gitProgram, root);
    EditGitIgnoreDialog dialog(ui.window.get(), {"sub/deep/test.log"});
    auto combo = dialog.findChild<QComboBox *>("comboBox_file"); ASSERT_NE(combo, nullptr);
    combo->setCurrentText(root + "/sub/.gitignore");
    auto directory = ignoreChoice(dialog, "/deep/"); ASSERT_NE(directory, nullptr);
    directory->click();
    QFile file(dialog.gitignorePath()); ASSERT_TRUE(file.open(QIODevice::WriteOnly));
    auto pattern = dialog.files().join('\n').toUtf8() + '\n'; ASSERT_EQ(file.write(pattern), pattern.size()); file.close();
    EXPECT_EQ(direct({"check-ignore", "--", "sub/deep/test.log", "sub/keep/deep/test.log"}).trimmed(), "sub/deep/test.log");
}
TEST_F(GitExecution, IgnoreDialogMultiplePathsUseOnlyCommonAncestors)
{
    if (runShutdownChild("GitExecution.IgnoreDialogMultiplePathsUseOnlyCommonAncestors", 20000)) return;
    ASSERT_TRUE(QDir().mkpath(root + "/sub/left")); ASSERT_TRUE(QDir().mkpath(root + "/sub/right"));
    write("sub/.gitignore", "# keep\n"); write("sub/left/.gitignore", ""); write("sub/right/.gitignore", "");
    QStringList selected{"sub/left/a.log", "sub/right/b.log"};
    for (auto const &name : selected) write(name);
    RefreshTestWindow ui(gitProgram, root);
    for (bool reverse : {false, true}) {
        auto names = selected; if (reverse) std::reverse(names.begin(), names.end());
        EditGitIgnoreDialog dialog(ui.window.get(), names);
        auto combo = dialog.findChild<QComboBox *>("comboBox_file"); ASSERT_NE(combo, nullptr);
        ASSERT_EQ(combo->count(), 2); EXPECT_EQ(combo->itemText(0), root + "/.gitignore");
        EXPECT_EQ(combo->itemText(1), root + "/sub/.gitignore");
        combo->setCurrentIndex(1); dialog.accept(); ASSERT_EQ(dialog.result(), QDialog::Accepted);
        EXPECT_TRUE(read("sub/.gitignore").startsWith("# keep\n"));
        EXPECT_EQ(ignored(selected), selected[0].toUtf8() + '\0' + selected[1].toUtf8() + '\0');
    }
}
TEST_F(GitExecution, IgnoreDialogMultipleLiteralPathsPreserveExistingBytes)
{
    if (runShutdownChild("GitExecution.IgnoreDialogMultipleLiteralPathsPreserveExistingBytes", 20000)) return;
    ASSERT_TRUE(QDir().mkpath(root + "/sub/keep"));
    QByteArray original = QByteArray("# existing\n") + char(0xff) + '\n';
    write("sub/.gitignore", original);
    QStringList selected, others;
    for (QString const &name : QStringList{"a[1].log", "back\\slash.log", "trailing ", "日本語 *?.log"}) {
        selected << "sub/" + name; others << "sub/keep/" + name;
        write(selected.back()); write(others.back());
    }
    write("sub/a1.log"); others << "sub/a1.log";
    RefreshTestWindow ui(gitProgram, root);
    EditGitIgnoreDialog dialog(ui.window.get(), selected);
    auto combo = dialog.findChild<QComboBox *>("comboBox_file"); ASSERT_NE(combo, nullptr);
    combo->setCurrentText(root + "/sub/.gitignore"); dialog.accept();
    ASSERT_EQ(dialog.result(), QDialog::Accepted); EXPECT_TRUE(read("sub/.gitignore").startsWith(original));
    QByteArray expected; for (auto const &name : selected) expected += name.toUtf8() + '\0';
    EXPECT_EQ(ignored(selected + others), expected);
}
TEST_F(GitExecution, IgnoreDialogEditsAllSelectedFilesBeforeSaving)
{
    if (runShutdownChild("GitExecution.IgnoreDialogEditsAllSelectedFilesBeforeSaving", 20000)) return;
    write(".gitignore", "# keep"); write("one.log"); write("two.log");
    RefreshTestWindow ui(gitProgram, root);
    EditGitIgnoreDialog dialog(ui.window.get(), {"one.log", "two.log"});
    QTimer::singleShot(0, &dialog, [&] {
        auto editor = dialog.findChild<TextEditDialog *>(); ASSERT_NE(editor, nullptr);
        EXPECT_EQ(editor->text(), "# keep\n/one.log\n/two.log\n");
        editor->setText(editor->text() + "# edited\n", false); editor->accept();
    });
    auto edit = dialog.findChild<QPushButton *>("pushButton_edit_file"); ASSERT_NE(edit, nullptr);
    edit->click(); EXPECT_EQ(dialog.result(), QDialog::Accepted);
    EXPECT_EQ(read(".gitignore"), "# keep\n/one.log\n/two.log\n# edited\n");
    EXPECT_EQ(ignored({"one.log", "two.log"}), QByteArray("one.log\0two.log\0", 16));
}
TEST_F(GitExecution, IgnoreDialogExcludesConfigurationAndRejectsInvalidInput)
{
    if (runShutdownChild("GitExecution.IgnoreDialogExcludesConfigurationAndRejectsInvalidInput", 20000)) return;
    ASSERT_TRUE(QDir().mkpath(root + "/sub")); write(".gitignore", "# keep\n"); write("sub/.gitignore", "# nested\n");
    write("new.log"); RefreshTestWindow ui(gitProgram, root);
    {
        EditGitIgnoreDialog dialog(ui.window.get(), {".gitignore", "sub/.gitignore", "new.log", "new.log"});
        EXPECT_EQ(dialog.files(), (QStringList{"/new.log"})); dialog.accept();
        EXPECT_EQ(dialog.result(), QDialog::Accepted);
        EXPECT_EQ(ignored({".gitignore", "sub/.gitignore", "new.log"}), QByteArray("new.log\0", 8));
    }
    auto saved = read(".gitignore");
    for (auto const &names : QList<QStringList>{{}, {".gitignore", "sub/.gitignore"}, {"bad\n*.log", "other"}, {"../outside", "other"}, {""}}) {
        EditGitIgnoreDialog dialog(ui.window.get(), names);
        EXPECT_TRUE(dialog.files().isEmpty());
        auto ok = dialog.findChild<QPushButton *>("pushButton_2"); ASSERT_NE(ok, nullptr); EXPECT_FALSE(ok->isEnabled());
        auto edit = dialog.findChild<QPushButton *>("pushButton_edit_file"); ASSERT_NE(edit, nullptr); EXPECT_FALSE(edit->isEnabled());
        auto error = dialog.findChild<QLabel *>("label_error"); ASSERT_NE(error, nullptr); EXPECT_FALSE(error->text().isEmpty());
        dialog.accept(); EXPECT_EQ(dialog.result(), QDialog::Rejected);
        EXPECT_EQ(read(".gitignore"), saved);
    }
}
TEST_F(GitExecution, IgnoreDialogReadFailureKeepsExistingRulesAndDialogOpen)
{
    if (runShutdownChild("GitExecution.IgnoreDialogReadFailureKeepsExistingRulesAndDialogOpen", 20000)) return;
    QByteArray original = "# keep\n*.keep\n"; write(".gitignore", original);
    RefreshTestWindow ui(gitProgram, root); EditGitIgnoreDialog dialog(ui.window.get(), {"one.log", "two.log"});
    auto path = root + "/.gitignore"; auto permissions = QFile::permissions(path);
    auto restore = qScopeGuard([&] { QFile::setPermissions(path, permissions); });
    ASSERT_TRUE(QFile::setPermissions(path, QFile::WriteOwner));
    DismissMessageBoxes errors; dialog.accept();
    EXPECT_EQ(errors.count, 1); EXPECT_EQ(dialog.result(), QDialog::Rejected);
    ASSERT_TRUE(QFile::setPermissions(path, permissions)); EXPECT_EQ(read(".gitignore"), original);
}
TEST_F(GitExecution, IgnoreDialogWriteFailureDoesNotFallBackToTruncatingOriginal)
{
    if (runShutdownChild("GitExecution.IgnoreDialogWriteFailureDoesNotFallBackToTruncatingOriginal", 20000)) return;
    ASSERT_TRUE(QDir().mkpath(root + "/locked"));
    QByteArray original = "# keep\n*.keep\n"; write("locked/.gitignore", original);
    RefreshTestWindow ui(gitProgram, root); EditGitIgnoreDialog dialog(ui.window.get(), {"locked/one.log", "locked/two.log"});
    auto combo = dialog.findChild<QComboBox *>("comboBox_file"); ASSERT_NE(combo, nullptr);
    combo->setCurrentText(root + "/locked/.gitignore");
    auto path = root + "/locked"; auto permissions = QFile::permissions(path);
    auto restore = qScopeGuard([&] { QFile::setPermissions(path, permissions); });
    ASSERT_TRUE(QFile::setPermissions(path, QFile::ReadOwner | QFile::ExeOwner));
    DismissMessageBoxes errors; dialog.accept();
    EXPECT_EQ(errors.count, 1); EXPECT_EQ(dialog.result(), QDialog::Rejected);
    EXPECT_EQ(read("locked/.gitignore"), original);
}
TEST_F(GitExecution, IgnoreSaveShortWriteOrCommitFailurePreservesOriginal)
{
    if (runShutdownChild("GitExecution.IgnoreSaveShortWriteOrCommitFailurePreservesOriginal", 20000)) return;
    QByteArray original = "# keep\n*.keep\n"; write(".gitignore", original);
    struct rlimit previous; ASSERT_EQ(getrlimit(RLIMIT_FSIZE, &previous), 0);
    auto handler = std::signal(SIGXFSZ, SIG_IGN);
    auto restore = qScopeGuard([&] { setrlimit(RLIMIT_FSIZE, &previous); std::signal(SIGXFSZ, handler); });
    auto limit = previous; limit.rlim_cur = 1024; ASSERT_EQ(setrlimit(RLIMIT_FSIZE, &limit), 0);
    DismissMessageBoxes errors;
    EXPECT_FALSE(TextEditDialog::writeFile(nullptr, root + "/.gitignore", QByteArray(8192, 'x')));
    EXPECT_EQ(errors.count, 1); EXPECT_EQ(read(".gitignore"), original);
}
TEST_F(GitExecution, IgnoreEditorKeepsDraftAfterSaveFailureAndCanRetry)
{
    if (runShutdownChild("GitExecution.IgnoreEditorKeepsDraftAfterSaveFailureAndCanRetry", 20000)) return;
    ASSERT_TRUE(QDir().mkpath(root + "/locked")); write("locked/.gitignore", "# keep\n");
    RefreshTestWindow ui(gitProgram, root);
    EditGitIgnoreDialog dialog(ui.window.get(), {"locked/one.log", "locked/two.log"});
    auto combo = dialog.findChild<QComboBox *>("comboBox_file"); ASSERT_NE(combo, nullptr);
    combo->setCurrentText(root + "/locked/.gitignore");
    auto path = root + "/locked"; auto permissions = QFile::permissions(path);
    auto restore = qScopeGuard([&] { QFile::setPermissions(path, permissions); });
    QString draft = "# keep\n/one.log\n/two.log\n# user edits\n";
    DismissMessageBoxes errors; QTimer actions; int attempts = 0;
    QObject::connect(&actions, &QTimer::timeout, &dialog, [&] {
        auto editor = dialog.findChild<TextEditDialog *>();
        if (!editor || !editor->isVisible()) return;
        if (attempts == 0) {
            editor->setText(draft, false);
            ASSERT_TRUE(QFile::setPermissions(path, QFile::ReadOwner | QFile::ExeOwner));
        } else {
            EXPECT_EQ(editor->text(), draft);
            EXPECT_EQ(read("locked/.gitignore"), "# keep\n");
            ASSERT_TRUE(QFile::setPermissions(path, permissions));
        }
        ++attempts; editor->accept();
    });
    actions.start(10);
    auto edit = dialog.findChild<QPushButton *>("pushButton_edit_file"); ASSERT_NE(edit, nullptr); edit->click();
    EXPECT_EQ(errors.count, 1); EXPECT_EQ(attempts, 2); EXPECT_EQ(dialog.result(), QDialog::Accepted);
    EXPECT_EQ(read("locked/.gitignore"), draft.toUtf8());
}
TEST_F(GitExecution, IgnoreEditorRejectsInvalidUtf8WithoutRewritingRules)
{
    if (runShutdownChild("GitExecution.IgnoreEditorRejectsInvalidUtf8WithoutRewritingRules", 20000)) return;
    QByteArray original = QByteArray("# existing\n") + char(0xff) + '\n'; write(".gitignore", original);
    RefreshTestWindow ui(gitProgram, root); EditGitIgnoreDialog dialog(ui.window.get(), {"one.log", "two.log"});
    DismissMessageBoxes errors;
    auto edit = dialog.findChild<QPushButton *>("pushButton_edit_file"); ASSERT_NE(edit, nullptr); edit->click();
    EXPECT_EQ(errors.count, 1); EXPECT_EQ(dialog.result(), QDialog::Rejected); EXPECT_EQ(read(".gitignore"), original);
}
TEST(Paths, RealpathReturnsAnAbsolutePath)
{
    QTemporaryDir directory; ASSERT_TRUE(directory.isValid());
    QFile file(directory.filePath("test.log")); ASSERT_TRUE(file.open(QIODevice::WriteOnly)); file.close();
    RestoreCurrentDirectory restore; ASSERT_TRUE(QDir::setCurrent(directory.path()));
    EXPECT_EQ(misc::realpath(QString("test.log")), directory.filePath("test.log"));
}
TEST_F(GitExecution, RefreshInvalidatesHeadCacheAndPreservesSelection)
{
    if (runShutdownChild("GitExecution.RefreshInvalidatesHeadCacheAndPreservesSelection", 20000)) return;
    auto first = direct({"rev-parse", "HEAD"}).trimmed();
    write("safe", "second\n"); direct({"commit", "-qam", "second"});
    auto second = direct({"rev-parse", "HEAD"}).trimmed();
    RefreshTestWindow ui(gitProgram, root); auto &window = *ui.window;
    ASSERT_EQ(ui.head().toString(), second.toStdString());
    auto table = window.findChild<QWidget *>("tableWidget_log"); ASSERT_NE(table, nullptr);
    for (QChar character : QString("baseline")) {
        QKeyEvent search(QEvent::KeyPress, Qt::Key_unknown, Qt::NoModifier, QString(character));
        QApplication::sendEvent(table, &search);
    }
    ASSERT_TRUE(window.isIncrementalSearching());
    ASSERT_EQ(ui.selectedCommit().toString(), first.toStdString());
    window.git().rev_parse("HEAD"); // Seed the command cache before changing HEAD externally.
    direct({"checkout", "--detach", QString::fromUtf8(first)});
    window.refresh();
    EXPECT_FALSE(window.isIncrementalSearching());
    EXPECT_EQ(ui.head().toString(), first.toStdString());
    EXPECT_EQ(ui.selectedCommit().toString(), first.toStdString());
    EXPECT_TRUE(window.currentBranch().flags & GitBranch::HeadDetachedAt);
    // Reset creates an uncommitted row; HEAD must still move to the real parent.
    direct({"checkout", "-B", "topic", QString::fromUtf8(second)}); window.refresh();
    window.git().rev_parse("HEAD");
    auto reset = window.findChild<QAction *>("action_reset_HEAD_1"); ASSERT_NE(reset, nullptr);
    reset->trigger();
    EXPECT_EQ(direct({"rev-parse", "HEAD"}).trimmed(), first);
    EXPECT_EQ(ui.head().toString(), first.toStdString());
    EXPECT_FALSE(ui.selectedCommit()); // Select remaining uncommitted changes.
}
TEST_F(GitExecution, CheckoutModesRefreshHeadAndBranchDisplay)
{
    if (runShutdownChild("GitExecution.CheckoutModesRefreshHeadAndBranchDisplay", 20000)) return;
    auto first = direct({"rev-parse", "HEAD"}).trimmed();
    write("safe", "second\n"); direct({"commit", "-qam", "second"});
    auto second = direct({"rev-parse", "HEAD"}).trimmed();
    RefreshTestWindow ui(gitProgram, root); auto &window = *ui.window;
    for (bool create : {false, true}) {
        direct({"checkout", "-B", "topic", QString::fromUtf8(second)}); window.refresh();
        window.git().rev_parse("HEAD");
        auto data = window.currentRepositoryData();
        int row = data->commit_log.find_index(GitHash(first.toStdString())); ASSERT_GE(row, 0);
        auto target = data->commit_log.at(row);
        QTimer::singleShot(0, &window, [&, create] {
            auto dialog = qobject_cast<QDialog *>(QApplication::activeModalWidget());
            ASSERT_NE(dialog, nullptr);
            auto radio = dialog->findChild<QRadioButton *>(create ? "radioButton_create_local_branch" : "radioButton_head_detached");
            ASSERT_NE(radio, nullptr); radio->click();
            if (create) {
                auto combo = dialog->findChild<QComboBox *>("comboBox_branch_name"); ASSERT_NE(combo, nullptr);
                combo->setEditText("created");
            }
            dialog->accept();
        });
        window.checkout(&window, target);
        EXPECT_EQ(direct({"rev-parse", "HEAD"}).trimmed(), first);
        EXPECT_EQ(ui.head().toString(), first.toStdString());
        auto branchLabel = window.findChild<QLabel *>("label_branch_name"); ASSERT_NE(branchLabel, nullptr);
        if (create) {
            EXPECT_EQ(window.currentBranchName(), "created"); EXPECT_EQ(branchLabel->text(), "created");
        } else {
            EXPECT_TRUE(window.currentBranch().flags & GitBranch::HeadDetachedAt);
            EXPECT_TRUE(branchLabel->text().contains("HEAD detached"));
        }
        EXPECT_EQ(ui.selectedCommit().toString(), first.toStdString());
    }
}
TEST_F(GitExecution, RebaseControlsRefreshHeadAndBranchDisplay)
{
    if (runShutdownChild("GitExecution.RebaseControlsRefreshHeadAndBranchDisplay", 20000)) return;
    auto first = direct({"rev-parse", "HEAD"}).trimmed();
    write("safe", "second\n"); direct({"commit", "-qam", "second"});
    auto second = direct({"rev-parse", "HEAD"}).trimmed();
    direct({"checkout", "-b", "upstream", QString::fromUtf8(first)});
    write("upstream", "upstream\n"); direct({"add", "upstream"}); direct({"commit", "-qm", "upstream"});
    RefreshTestWindow ui(gitProgram, root); auto &window = *ui.window;
    for (auto action : {"action_rebase_abort", "action_rebase_continue", "action_rebase_quit"}) {
        direct({"checkout", "-B", "topic", QString::fromUtf8(second)});
        QProcess rebase;
        rebase.start(gitProgram, {"-C", root, "rebase", "--exec", "false", "upstream"});
        ASSERT_TRUE(rebase.waitForFinished(10000)); ASSERT_NE(rebase.exitCode(), 0);
        window.refresh(); window.git().rev_parse("HEAD");
        auto control = window.findChild<QAction *>(action); ASSERT_NE(control, nullptr); control->trigger();
        auto actual = direct({"rev-parse", "HEAD"}).trimmed();
        EXPECT_EQ(ui.head().toString(), actual.toStdString()) << action;
        EXPECT_FALSE(QFileInfo::exists(root + "/.git/rebase-merge")) << action;
        if (std::string(action) == "action_rebase_quit")
            EXPECT_TRUE(window.currentBranch().flags & (GitBranch::HeadDetachedAt | GitBranch::HeadDetachedFrom));
        else
            EXPECT_EQ(window.currentBranchName(), "topic");
    }
}
TEST_F(GitExecution, TagCompletionRefreshesLabelsAndKeepsSelectedCommit)
{
    if (runShutdownChild("GitExecution.TagCompletionRefreshesLabelsAndKeepsSelectedCommit", 20000)) return;
    auto first = direct({"rev-parse", "HEAD"}).trimmed();
    write("safe", "second\n"); direct({"commit", "-qam", "second"});
    QTemporaryDir remote; ASSERT_TRUE(remote.isValid());
    direct({"init", "--bare", remote.path()}); direct({"remote", "add", "origin", remote.path()});
    RefreshTestWindow ui(gitProgram, root); auto &window = *ui.window;
    ASSERT_TRUE(window.jumpToCommit(GitHash(first.toStdString())));
    window.addTag("refresh-test");
    ASSERT_TRUE(RefreshTestWindow::waitFor([&] { return ui.hasTag("refresh-test"); }));
    EXPECT_EQ(direct({"rev-parse", "refresh-test"}).trimmed(), first);
    EXPECT_EQ(ui.selectedCommit().toString(), first.toStdString());
    window.deleteTags(std::vector<std::string>{"refresh-test"});
    ASSERT_TRUE(RefreshTestWindow::waitFor([&] { return !ui.hasTag("refresh-test"); }));
    EXPECT_TRUE(direct({"tag", "--list", "refresh-test"}).trimmed().isEmpty());
    EXPECT_EQ(ui.selectedCommit().toString(), first.toStdString());
    // The local tag changed even if its subsequent push fails.
    direct({"remote", "set-url", "origin", remote.path() + "/missing.git"});
    window.addTag("local-only");
    ASSERT_TRUE(RefreshTestWindow::waitFor([&] { return ui.hasTag("local-only"); }));
    EXPECT_EQ(direct({"rev-parse", "local-only"}).trimmed(), first);
    EXPECT_EQ(ui.selectedCommit().toString(), first.toStdString());
}

TEST_F(GitExecution, TagCompletionDoesNotRefreshAnotherRepository)
{
    if (runShutdownChild("GitExecution.TagCompletionDoesNotRefreshAnotherRepository", 20000)) return;
    QTemporaryDir remote, other; ASSERT_TRUE(remote.isValid()); ASSERT_TRUE(other.isValid());
    direct({"init", "--bare", remote.path()}); direct({"remote", "add", "origin", remote.path()});
    direct({"clone", "-q", root, other.path()});
    RefreshTestWindow ui(gitProgram, root); auto &window = *ui.window;
    int reloads = 0, completions = 0;
    QObject::connect(&window, &MainWindow::sigSetCommitLog, &window, [&](CommitLogExchangeData const &) { ++reloads; });
    QObject::connect(&window, &MainWindow::sigPtyProcessCompleted, &window, [&](bool, PtyProcessCompleted const &) { ++completions; });
    window.addTag("old-repository-tag");
    // A completion queued during opening must check the newly selected
    // repository, even before its GitRunner has replaced the previous one.
    window.autoOpenRepository(other.path(), false);
    ASSERT_TRUE(RefreshTestWindow::waitFor([&] { return completions > 0; }));
    EXPECT_EQ(window.currentWorkingCopyDir(), other.path());
    EXPECT_EQ(reloads, 1);
    EXPECT_FALSE(ui.hasTag("old-repository-tag"));
    EXPECT_EQ(direct({"tag", "--list", "old-repository-tag"}).trimmed(), "old-repository-tag");
}


TEST_F(GitExecution, GuitarPtyLogBatchesOutputAndFlushesBeforeTheNextRequest)
{
    if (runShutdownChild("GitExecution.GuitarPtyLogBatchesOutputAndFlushesBeforeTheNextRequest", 20000)) return;
    QString const wrapper = root + "/git-wrapper";
    QByteArray script = R"SH(#!/bin/sh
for arg do
    if [ "$arg" = push ]; then
        if test -e "$GUITAR_TEST_PTY_MARKER"; then
            printf 'next-request\n'
        else
            : > "$GUITAR_TEST_PTY_MARKER"
            printf 'Receiving objects: 42%% ('
            sleep .04
            printf '42/100)\r'
            awk 'BEGIN { for (i = 0; i < 8192; ++i) print "log 1234567 abcd efgh ijkl mnop qrst uvwx yzab cdef ghij klmn" }'
            printf 'final-output'
        fi
        exit 0
    fi
done
exec "$GUITAR_TEST_REAL_GIT" "$@"
)SH";
    write("git-wrapper", script);
    ASSERT_TRUE(QFile::setPermissions(wrapper, QFileDevice::ReadOwner | QFileDevice::WriteOwner | QFileDevice::ExeOwner));
    qputenv("GUITAR_TEST_REAL_GIT", gitProgram.toUtf8());
    qputenv("GUITAR_TEST_PTY_MARKER", (root + "/pty-marker").toUtf8());
    auto unset = qScopeGuard([] {
        qunsetenv("GUITAR_TEST_REAL_GIT");
        qunsetenv("GUITAR_TEST_PTY_MARKER");
    });
    direct({"remote", "add", "origin", root + "/unused.git"});
    RefreshTestWindow ui(wrapper, root);
    auto &window = *ui.window;
    auto *push = window.findChild<QAction *>("action_push_all_tags");
    ASSERT_NE(push, nullptr);

    QByteArray output;
    qsizetype max_batch = 0;
    int batches = 0;
    bool reported_progress = false;
    QElapsedTimer duration;
    QElapsedTimer gap;
    qint64 max_gap_us = 0;
    QTimer heartbeat;
    heartbeat.setInterval(1);
    heartbeat.setTimerType(Qt::PreciseTimer);
    QObject::connect(&heartbeat, &QTimer::timeout, &window, [&] {
        max_gap_us = std::max(max_gap_us, gap.nsecsElapsed() / 1000);
        gap.restart();
    });
    QObject::connect(&window, &MainWindow::sigWriteLog, &window, [&](LogData const &log, LogChannel channel) {
        if (channel != LogChannel::PTY) return;
        output += log.data;
        max_batch = std::max(max_batch, log.data.size());
        ++batches;
    });
    QObject::connect(&window, &MainWindow::signalShowStatusInfo, &window, [&](StatusInfo const &info) {
        if (info.message_ && info.message_->text == "Receiving objects" && info.progress_
                && std::abs(*info.progress_ - 0.42f) < 0.001f) reported_progress = true;
    });
    duration.start();
    gap.start();
    heartbeat.start();
    push->trigger();
    push->trigger();
    while (!output.endsWith("next-request\r\n") && duration.elapsed() < 10000) {
        QApplication::processEvents(QEventLoop::AllEvents);
        QThread::msleep(1);
    }
    heartbeat.stop();
    RecordProperty("pty_bytes", std::to_string(output.size()));
    RecordProperty("pty_batches", batches);
    RecordProperty("pty_max_batch_bytes", std::to_string(max_batch));
    RecordProperty("pty_elapsed_ms", std::to_string(duration.elapsed()));
    RecordProperty("pty_gui_max_gap_us", std::to_string(max_gap_us));
    QByteArray const line = "log 1234567 abcd efgh ijkl mnop qrst uvwx yzab cdef ghij klmn\r\n";
    QByteArray const expected = "Receiving objects: 42% (42/100)\r"
        + line.repeated(8192) + "final-outputnext-request\r\n";
    EXPECT_TRUE(output == expected);
    EXPECT_GT(max_batch, 1024);
    EXPECT_LE(max_batch, 32 * 1024);
    EXPECT_LT(batches, 60);
    EXPECT_TRUE(reported_progress);
}

int main(int argc, char **argv)
{
    if (argc >= 2 && std::string(argv[1]) == "--echo-argv") {
        for (int i = 2; i < argc; ++i) { auto value = QByteArray(argv[i]).toHex(); fwrite(value.data(), 1, value.size(), stdout); putchar('\n'); }
        return 0;
    }
    QApplication app(argc, argv); executable = QCoreApplication::applicationFilePath();
    WebClient::initialize(); ApplicationGlobal state; global = &state;
    if (argc == 3 && std::string(argv[1]) == "--tls-check") {
        WebClient legacy(state.webcx()); InetClient::Request request(argv[2]);
        int oldStatus = legacy.get(request); AiHttp secure; int status = secure.get(request);
        printf("strict=%d legacy=%d ai=%d\n", state.webcx()->is_strict_certificate_verification(), oldStatus, status);
        return !state.webcx()->is_strict_certificate_verification() || oldStatus >= 0 || status >= 0;
    }
    state.file_type_detector = loadPlugin<FileType, FileTypeInterface>("filetypeplugin");
    if (!state.file_type_detector) return 2;
    ::testing::InitGoogleTest(&argc, argv); int result = RUN_ALL_TESTS();
    WebClient::cleanup(); return result;
}
