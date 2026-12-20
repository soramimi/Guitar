#include <gtest/gtest.h>
#include <QApplication>
#include <QComboBox>
#include <QDialog>
#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLineEdit>
#include <QListWidget>
#include <QMessageBox>
#include <QProgressDialog>
#include <QPushButton>
#include <QSignalBlocker>
#include <QTableWidget>
#include <QTemporaryDir>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTimer>
#include <QThread>
#include <QElapsedTimer>
#include "../../src/ApplicationGlobal.h"
#include "../../src/SelectAiModelDialog.h"
#include "../../src/SelectAiModelPresetDialog.h"
#include "../../src/QueryAiModelDialog.h"
#include "../../src/ManageApiKeysDialog.h"
#include "../../src/localvault/src/app/SecretVault.h"
#include "../../src/localvault/src/storage/FileBackend.h"

using namespace GenerativeAI;
namespace {
class ModelSettings : public ::testing::Test {
protected:
    QTemporaryDir directory;
    QString oldSecret, oldConfig;
    std::unique_ptr<localvault::VaultWithBackend> oldVault;
    ModelConf custom, other;
    void SetUp() override {
        ASSERT_TRUE(directory.isValid()); oldSecret = global->app_secret_config_dir; oldConfig = global->config_file_path;
        oldVault = std::move(global->vault_); global->app_secret_config_dir = directory.path(); global->config_file_path = directory.filePath("settings.ini");
        global->vault_ = std::make_unique<localvault::VaultWithBackend>();
        global->vault_->backend.backend = std::make_unique<localvault::FileBackend>(directory.filePath("vault").toStdString());
        global->vault_->vault = std::make_unique<localvault::Vault>(global->vault_->backend.backend.get());
        localvault::SecureBuffer pin("test-only", 9);
        ASSERT_EQ(global->vault_->vault->setup(pin), localvault::VaultError::None);
        ASSERT_EQ(global->vault_->vault->unlock(pin), localvault::VaultError::None);
        custom.guid = "custom-guid"; custom.name = "Custom"; custom.model = Model(ProviderID::Custom, "literal-model");
        custom.model.model_name_ = "sakura:literal-model";
        custom.model.set_endpoint_url("http://127.0.0.1:1/custom/messages");
        custom.model.api_compatibility_override = ProviderID::Anthropic;
        custom.api_type = std::string(api_anthropic_messages_v1); custom.api_key_symbol = "DUMMY_CUSTOM_SYMBOL"; custom.api_key_method = std::string(key_store_encryption);
        other = custom; other.guid = "other-guid"; other.name = "Other"; other.model.model_name_ = "other-model";
        other.api_type = std::string(api_google_gemini_v1); other.model.api_compatibility_override = ProviderID::Google;
        ASSERT_TRUE(ModelConf::save(nullptr, global->aimodels_json_path().toStdString().c_str(), {custom, other}));
        AiApiKeys keys; keys.emplace(custom.api_key_symbol, {AiApiKeys::KeyFrom::LocalSecret, "DUMMY_OLD"});
        ASSERT_TRUE(keys.save(global->vault_->vault.get()));
    }
    void TearDown() override { global->vault_ = std::move(oldVault); global->app_secret_config_dir = oldSecret; global->config_file_path = oldConfig; }
    QByteArray file(QString const &path) { QFile f(path); if (!f.open(QIODevice::ReadOnly)) return {}; return f.readAll(); }
    QByteArray models() { return file(global->aimodels_json_path()); }
    QByteArray keys() { return file(directory.filePath("apikeys.bin")); }
    template<class T> T *widget(SelectAiModelDialog &dialog, char const *name) {
        auto object = dialog.findChild<T *>(name); EXPECT_NE(object, nullptr); return object;
    }
    bool request(SelectAiModelDialog &dialog, const char *slot) {
        if (!QMetaObject::invokeMethod(&dialog, slot)) return false;
        QElapsedTimer timer;
        timer.start();
        while (dialog.isVisible() && timer.elapsed() < 4000) {
            QApplication::processEvents();
            if (!dialog.findChild<QProgressDialog *>() && QApplication::activeModalWidget() == &dialog) return true;
            QThread::msleep(1);
        }
        return false;
    }
    template<class F> int run(SelectAiModelDialog &dialog, F action) {
        QTimer::singleShot(5000, &dialog, [&dialog] { ADD_FAILURE() << "Model dialog timed out"; for (auto w : QApplication::topLevelWidgets()) if (auto d = qobject_cast<QDialog *>(w)) d->reject(); dialog.reject(); });
        QTimer::singleShot(0, &dialog, [&] { action(dialog); });
        return dialog.exec(nullptr);
    }
    std::string storedKey() { AiApiKeys loaded; EXPECT_TRUE(loaded.load(global->vault_->vault.get())); auto key = loaded.get_api_key(custom.api_key_symbol); return key ? key->api_key : ""; }
};
}
TEST_F(ModelSettings, CustomRoundTripAndRenderingPreserveEveryField)
{
    SelectAiModelDialog dialog(nullptr);
    ASSERT_EQ(run(dialog, [&](auto &d) {
        auto provider = widget<QComboBox>(d, "comboBox_provider"); auto api = widget<QComboBox>(d, "comboBox_api_type");
        auto endpoint = widget<QLineEdit>(d, "lineEdit_endpoint_url"); auto symbol = widget<QLineEdit>(d, "lineEdit_cred_symbol"); auto model = widget<QComboBox>(d, "comboBox_model");
        EXPECT_EQ(api->currentData().toInt(), static_cast<int>(ProviderID::Anthropic));
        provider->setCurrentIndex(provider->findData(static_cast<int>(ProviderID::OpenAI_responses)));
        provider->setCurrentIndex(provider->findData(static_cast<int>(ProviderID::Custom)));
        EXPECT_EQ(endpoint->text().toStdString(), custom.model.endpoint_url()); EXPECT_EQ(symbol->text().toStdString(), custom.api_key_symbol);
        EXPECT_EQ(model->currentText().toStdString(), custom.model.model_name()); EXPECT_EQ(api->currentData().toInt(), static_cast<int>(ProviderID::Anthropic));
        auto list = widget<QListWidget>(d, "listWidget_items"); list->setCurrentRow(1);
        EXPECT_EQ(api->currentData().toInt(), static_cast<int>(ProviderID::Google)); list->setCurrentRow(0);
        QMetaObject::invokeMethod(&d, "on_pushButton_down_clicked"); QMetaObject::invokeMethod(&d, "on_pushButton_up_clicked");
        EXPECT_EQ(model->currentText().toStdString(), custom.model.model_name()); d.accept();
    }), QDialog::Accepted);
    auto loaded = ModelConf::load(nullptr, global->aimodels_json_path().toStdString().c_str()); ASSERT_TRUE(loaded); ASSERT_EQ(loaded->size(), 2u);
    auto const &actual = loaded->at(0); EXPECT_EQ(actual.model.endpoint_url(), custom.model.endpoint_url()); EXPECT_EQ(actual.api_key_symbol, custom.api_key_symbol);
    EXPECT_EQ(actual.model.model_name(), custom.model.model_name()); EXPECT_EQ(actual.model.api_compatibility(), ProviderID::Anthropic); EXPECT_EQ(actual.api_type, custom.api_type);
    EXPECT_TRUE(QJsonDocument::fromJson(models()).object().value("items").isObject());
}

TEST_F(ModelSettings, ClearingLocalEndpointKeepsEditedModelOnSaveAndReopen)
{
    auto local = custom;
    local.model = Model(ProviderID::Ollama, "ollama://[::1]:11435/original");
    local.model.set_endpoint_url("http://127.0.0.1:2345/api/generate");
    const auto path = global->aimodels_json_path().toStdString();
    ASSERT_TRUE(ModelConf::save(nullptr, path.c_str(), {local}));

    SelectAiModelDialog dialog(nullptr);
    ASSERT_EQ(run(dialog, [&](auto &d) {
        widget<QComboBox>(d, "comboBox_model")->setCurrentText("edited");
        widget<QLineEdit>(d, "lineEdit_endpoint_url")->clear();
        d.accept();
    }), QDialog::Accepted);

    const auto record = QJsonDocument::fromJson(models()).object().value("items").toObject().value("item").toObject();
    EXPECT_EQ(record.value("model").toString().toStdString(), "edited");
    EXPECT_EQ(record.value("model_uri").toString().toStdString(), "ollama://[::1]:11435/original");
    EXPECT_TRUE(record.value("endpoint_url").toString().isEmpty());

    SelectAiModelDialog reopened(nullptr);
    EXPECT_EQ(run(reopened, [&](auto &d) {
        EXPECT_EQ(widget<QComboBox>(d, "comboBox_model")->currentText().toStdString(), "edited");
        d.reject();
    }), QDialog::Rejected);
}

TEST_F(ModelSettings, LoadsLegacyModelAndDistinguishesMissingAndEmptyNames)
{
    const auto verify = [&](const QByteArray &data, std::string_view name, std::string_view host, int port) {
        QFile file(global->aimodels_json_path());
        ASSERT_TRUE(file.open(QIODevice::WriteOnly | QIODevice::Truncate));
        ASSERT_EQ(file.write(data), data.size());
        file.close();
        const auto path = file.fileName().toStdString();
        const auto loaded = ModelConf::load(nullptr, path.c_str());
        ASSERT_TRUE(loaded);
        ASSERT_EQ(loaded->size(), 1u);
        const auto &model = loaded->front().model;
        EXPECT_EQ(model.model_name(), name);
        EXPECT_EQ(model.host(), host);
        EXPECT_EQ(model.port(), port);
    };

    verify(R"({"items":{"item":{"provider":"ollama","model":"edited"}}})", "edited", "localhost", 11434);
    verify(R"({"items":{"item":{"provider":"ollama","model":"edited","endpoint_url":"http://127.0.0.1:2345/api/generate"}}})",
           "edited", "127.0.0.1", 2345);
    verify(R"({"items":{"item":{"provider":"custom","model":"openrouter:literal"}}})", "openrouter:literal", "", 0);
    verify(R"({"items":{"item":{"provider":"ollama","model_uri":"ollama://[::1]:11435/original","model":"edited"}}})",
           "edited", "::1", 11435);
    verify(R"({"items":{"item":{"provider":"ollama","model_uri":"ollama://[::1]:11435/original","model":"edited","endpoint_url":"http://localhost:2345"}}})",
           "edited", "localhost", 2345);
    verify(R"({"items":{"item":{"provider":"llamacpp","model_uri":"llamacpp://localhost/original"}}})",
           "original", "localhost", 8080);
    verify(R"({"items":{"item":{"provider":"llamacpp","model_uri":"llamacpp://localhost/original","model":""}}})",
           "", "localhost", 8080);
}

TEST_F(ModelSettings, PendingKeySurvivesSelectionAndManagerCancel)
{
    auto original = keys(); SelectAiModelDialog dialog(nullptr);
    ASSERT_EQ(run(dialog, [&](auto &d) {
        auto key = widget<QLineEdit>(d, "lineEdit_cred_api_key"); key->setText("DUMMY_NEW"); auto list = widget<QListWidget>(d, "listWidget_items"); list->setCurrentRow(1); list->setCurrentRow(0);
        EXPECT_EQ(key->text(), "DUMMY_NEW");
        QTimer::singleShot(0, &d, [] { for (auto w : QApplication::topLevelWidgets()) if (auto child = qobject_cast<ManageApiKeysDialog *>(w)) child->reject(); });
        QMetaObject::invokeMethod(&d, "on_pushButton_manage_api_keys_clicked");
        EXPECT_EQ(keys(), original); EXPECT_EQ(key->text(), "DUMMY_NEW"); d.accept();
    }), QDialog::Accepted);
    EXPECT_EQ(storedKey(), "DUMMY_NEW");
}
TEST_F(ModelSettings, ManagerAcceptAndParentCancelDoNotPersistDraft)
{
    auto originalKeys = keys(), originalModels = models(); SelectAiModelDialog dialog(nullptr);
    ASSERT_EQ(run(dialog, [&](auto &d) {
        QTimer::singleShot(0, &d, [] { for (auto w : QApplication::topLevelWidgets()) if (auto child = qobject_cast<ManageApiKeysDialog *>(w)) {
            child->findChild<QTableWidget *>("tableWidget")->item(0, 1)->setText("DUMMY_CHILD"); child->accept();
        }});
        QMetaObject::invokeMethod(&d, "on_pushButton_manage_api_keys_clicked");
        EXPECT_EQ(widget<QLineEdit>(d, "lineEdit_cred_api_key")->text(), "DUMMY_CHILD"); d.reject();
    }), QDialog::Rejected);
    EXPECT_EQ(keys(), originalKeys); EXPECT_EQ(models(), originalModels);
    ASSERT_EQ(run(dialog, [&](auto &d) { EXPECT_EQ(widget<QLineEdit>(d, "lineEdit_cred_api_key")->text(), "DUMMY_OLD"); d.reject(); }), QDialog::Rejected);
}
TEST_F(ModelSettings, FailedAndCancelledQueriesDoNotClearModel)
{
    SelectAiModelDialog dialog(nullptr);
    ASSERT_EQ(run(dialog, [&](auto &d) {
        auto model = widget<QComboBox>(d, "comboBox_model");
        { QSignalBlocker blocker(model); model->addItem(QString::fromStdString(custom.model.model_name())); }
        QTimer warnings; QObject::connect(&warnings, &QTimer::timeout, &d, [] { for (auto w : QApplication::topLevelWidgets()) if (auto message = qobject_cast<QMessageBox *>(w)) message->reject(); }); warnings.start(10);
        EXPECT_TRUE(request(d, "on_pushButton_query_models_clicked")); warnings.stop(); EXPECT_EQ(model->currentText().toStdString(), custom.model.model_name());
        QTcpServer server; ASSERT_TRUE(server.listen(QHostAddress::LocalHost));
        QObject::connect(&server, &QTcpServer::newConnection, &server, [&] {
            auto socket = server.nextPendingConnection(); QObject::connect(socket, &QTcpSocket::readyRead, socket, [socket] {
                socket->readAll(); QByteArray body = R"({"data":[{"id":"new-model"}]})";
                socket->write("HTTP/1.1 200 OK\r\nContent-Length: " + QByteArray::number(body.size()) + "\r\nConnection: close\r\n\r\n" + body); socket->disconnectFromHost();
            });
        });
        widget<QLineEdit>(d, "lineEdit_endpoint_url")->setText("http://127.0.0.1:" + QString::number(server.serverPort()) + "/v1/chat/completions");
        QTimer cancel; QObject::connect(&cancel, &QTimer::timeout, &d, [] { for (auto w : QApplication::topLevelWidgets()) if (auto child = qobject_cast<QueryAiModelDialog *>(w)) child->reject(); }); cancel.start(10);
        EXPECT_TRUE(request(d, "on_pushButton_query_models_clicked")); cancel.stop(); EXPECT_EQ(model->currentText().toStdString(), custom.model.model_name()); d.reject();
    }), QDialog::Rejected);
}

TEST_F(ModelSettings, ShowsSafeInputErrorAndRetainsEndpointDraft)
{
    SelectAiModelDialog dialog(nullptr);
    ASSERT_EQ(run(dialog, [&](auto &d) {
        auto model = widget<QComboBox>(d, "comboBox_model");
        auto endpoint = widget<QLineEdit>(d, "lineEdit_endpoint_url");
        model->setCurrentText("edited-model");
        const QString draft = "http://127.0.0.1:/v1/messages?key=DUMMY_SECRET";
        endpoint->setText(draft);

        for (const char *slot : {"on_pushButton_query_models_clicked", "on_pushButton_test_hello_clicked"}) {
            QString message;
            QTimer dismiss;
            QObject::connect(&dismiss, &QTimer::timeout, &d, [&] {
                if (auto *warning = qobject_cast<QMessageBox *>(QApplication::activeModalWidget())) {
                    message = warning->text();
                    warning->accept();
                }
            });
            dismiss.start(10);
            EXPECT_TRUE(request(d, slot));
            EXPECT_TRUE(message.contains("1 to 65535")) << message.toStdString();
            EXPECT_FALSE(message.contains("DUMMY_SECRET"));
            EXPECT_EQ(model->currentText(), QString("edited-model"));
            EXPECT_EQ(endpoint->text(), draft);
        }
        d.reject();
    }), QDialog::Rejected);
}

TEST_F(ModelSettings, CancelsGeminiModelQueryDuringPaginationAndKeepsDraft)
{
    int requests = 0;
    bool clicked_cancel = false;
    bool fallback_response = false;
    bool warning_shown = false;
    QTcpServer server;
    ASSERT_TRUE(server.listen(QHostAddress::LocalHost));
    const QString draft_url = "http://127.0.0.1:" + QString::number(server.serverPort()) + "/v1beta";
    const auto before = models();

    SelectAiModelDialog dialog(nullptr);
    QObject::connect(&server, &QTcpServer::newConnection, &dialog, [&] {
        auto *socket = server.nextPendingConnection();
        QObject::connect(socket, &QTcpSocket::readyRead, socket, [&, socket, input = QByteArray{}]() mutable {
            input += socket->readAll();
            if (!input.contains("\r\n\r\n")) return;
            ++requests;
            if (requests == 1) {
                const QByteArray body = R"({"models":[{"name":"models/partial"}],"nextPageToken":"next"})";
                socket->write("HTTP/1.1 200 OK\r\nContent-Length: " + QByteArray::number(body.size()) +
                              "\r\nConnection: close\r\n\r\n" + body);
                socket->disconnectFromHost();
            } else if (requests == 2) {
                EXPECT_TRUE(input.startsWith("GET /v1beta/models?pageToken=next HTTP/"));
                auto *progress = dialog.findChild<QProgressDialog *>();
                auto *cancel = progress ? progress->findChild<QPushButton *>() : nullptr;
                EXPECT_NE(cancel, nullptr);
                if (cancel) {
                    clicked_cancel = true;
                    cancel->click();
                }
                QTimer::singleShot(1500, socket, [&, socket] {
                    if (socket->state() == QAbstractSocket::UnconnectedState) return;
                    fallback_response = true;
                    socket->write("HTTP/1.1 500 Mock\r\nContent-Length: 0\r\nConnection: close\r\n\r\n");
                    socket->disconnectFromHost();
                });
            }
        });
    });
    ASSERT_EQ(run(dialog, [&](auto &d) {
        widget<QListWidget>(d, "listWidget_items")->setCurrentRow(1);
        auto model = widget<QComboBox>(d, "comboBox_model");
        auto endpoint = widget<QLineEdit>(d, "lineEdit_endpoint_url");
        model->setCurrentText("edited-model");
        endpoint->setText(draft_url);
        QTimer warnings;
        QObject::connect(&warnings, &QTimer::timeout, &d, [&] {
            if (auto *message = qobject_cast<QMessageBox *>(QApplication::activeModalWidget())) {
                warning_shown = true;
                message->reject();
            }
        });
        warnings.start(10);
        EXPECT_TRUE(request(d, "on_pushButton_query_models_clicked"));
        EXPECT_EQ(model->currentText(), QString("edited-model"));
        EXPECT_EQ(endpoint->text(), draft_url);
        d.reject();
    }), QDialog::Rejected);
    EXPECT_EQ(requests, 2);
    EXPECT_TRUE(clicked_cancel);
    EXPECT_FALSE(fallback_response);
    EXPECT_FALSE(warning_shown);
    EXPECT_EQ(models(), before);
}

TEST_F(ModelSettings, PresetAppendsAndSelectsNewModelWithoutOverwritingDraft)
{
    SelectAiModelDialog dialog(nullptr);
    Model selected;
    ASSERT_EQ(run(dialog, [&](auto &d) {
        auto list = widget<QListWidget>(d, "listWidget_items");
        widget<QLineEdit>(d, "lineEdit_name")->setText("Edited draft");
        QTimer::singleShot(0, &d, [&] {
            auto child = qobject_cast<SelectAiModelPresetDialog *>(QApplication::activeModalWidget());
            ASSERT_NE(child, nullptr);
            child->findChild<QTableWidget *>("tableWidget")->setCurrentCell(0, 0);
            selected = child->selectedModel();
            child->accept();
        });
        widget<QPushButton>(d, "pushButton_load_preset")->click();
        ASSERT_TRUE(static_cast<bool>(selected));
        EXPECT_EQ(list->count(), 3);
        EXPECT_EQ(list->currentRow(), 2);
        EXPECT_EQ(list->currentItem()->text().toStdString(), selected.model_name());
        EXPECT_EQ(widget<QComboBox>(d, "comboBox_api_type")->currentText().toStdString(), api_type_name(selected.api_compatibility()));
        d.accept();
    }), QDialog::Accepted);
    auto loaded = ModelConf::load(nullptr, global->aimodels_json_path().toStdString().c_str());
    ASSERT_TRUE(loaded);
    ASSERT_EQ(loaded->size(), 3u);
    EXPECT_EQ(loaded->at(0).guid, custom.guid);
    EXPECT_EQ(loaded->at(0).name, "Edited draft");
    EXPECT_EQ(loaded->at(0).model.model_name(), custom.model.model_name());
    EXPECT_EQ(loaded->at(0).api_key_symbol, custom.api_key_symbol);
    EXPECT_EQ(loaded->at(1).guid, other.guid);
    auto const &preset = loaded->back();
    EXPECT_FALSE(preset.guid.empty());
    EXPECT_NE(preset.guid, custom.guid);
    EXPECT_NE(preset.guid, other.guid);
    EXPECT_EQ(preset.model.model_name(), selected.model_name());
    EXPECT_EQ(preset.api_type, api_type_name(selected.api_compatibility()));
    EXPECT_EQ(preset.api_key_method, key_store_environment);
}

TEST_F(ModelSettings, PresetAvailableWithEmptyListAndCancelAddsNothing)
{
    ASSERT_TRUE(QFile::remove(global->aimodels_json_path()));
    SelectAiModelDialog dialog(nullptr);
    EXPECT_EQ(run(dialog, [&](auto &d) {
        auto button = widget<QPushButton>(d, "pushButton_load_preset");
        auto list = widget<QListWidget>(d, "listWidget_items");
        ASSERT_TRUE(button->isEnabled());
        for (bool accept : {false, true}) {
            QTimer::singleShot(0, &d, [accept] {
                auto child = qobject_cast<SelectAiModelPresetDialog *>(QApplication::activeModalWidget());
                ASSERT_NE(child, nullptr);
                child->findChild<QTableWidget *>("tableWidget")->setCurrentCell(0, 0);
                if (accept) child->accept();
                else child->reject();
            });
            button->click();
            EXPECT_EQ(list->count(), accept ? 1 : 0);
            EXPECT_EQ(list->currentRow(), accept ? 0 : -1);
        }
        d.reject();
    }), QDialog::Rejected);
    EXPECT_FALSE(QFile::exists(global->aimodels_json_path()));
}

TEST_F(ModelSettings, EncryptionFailurePreservesBothExistingFiles)
{
    auto originalKeys = keys(), originalModels = models(); AiApiKeys draft; draft.emplace(custom.api_key_symbol, {AiApiKeys::KeyFrom::LocalSecret, "DUMMY_NEW"});
    global->vault_->vault->lock(); EXPECT_FALSE(draft.save(global->vault_->vault.get())); EXPECT_EQ(keys(), originalKeys); EXPECT_EQ(models(), originalModels);
    localvault::SecureBuffer pin("test-only", 9); ASSERT_EQ(global->vault_->vault->unlock(pin), localvault::VaultError::None);
    SelectAiModelDialog dialog(nullptr);
    EXPECT_EQ(run(dialog, [&](auto &d) {
        widget<QLineEdit>(d, "lineEdit_cred_api_key")->setText("DUMMY_NEW"); global->vault_->vault->lock();
        QTimer::singleShot(0, &d, [] { for (auto w : QApplication::topLevelWidgets()) if (auto message = qobject_cast<QMessageBox *>(w)) message->reject(); });
        d.accept(); EXPECT_TRUE(d.isVisible()); EXPECT_EQ(keys(), originalKeys); EXPECT_EQ(models(), originalModels); d.reject();
    }), QDialog::Rejected);
}
TEST_F(ModelSettings, CorruptInputBlocksSaveAndLegacyRecordsDoNotInheritFields)
{
    QFile file(global->aimodels_json_path()); ASSERT_TRUE(file.open(QIODevice::WriteOnly | QIODevice::Truncate));
    file.write(R"({"items":{"item":{"guid":"one","provider":"custom","model":"first","endpoint_url":"http://first.invalid"},"item":{"guid":"two","provider":"custom","model":"second"}}})"); file.close();
    auto loaded = ModelConf::load(nullptr, file.fileName().toStdString().c_str()); ASSERT_TRUE(loaded); ASSERT_EQ(loaded->size(), 2u); EXPECT_TRUE(loaded->at(1).model.endpoint_url().empty());
    ASSERT_TRUE(file.open(QIODevice::WriteOnly | QIODevice::Truncate)); file.write("not json"); file.close(); auto corrupt = models(); auto originalKeys = keys();
    EXPECT_FALSE(ModelConf::load(nullptr, file.fileName().toStdString().c_str()));
    SelectAiModelDialog dialog(nullptr); EXPECT_FALSE(dialog.load(nullptr)); EXPECT_FALSE(dialog.save(nullptr)); EXPECT_EQ(models(), corrupt); EXPECT_EQ(keys(), originalKeys);
}
TEST_F(ModelSettings, FailedMetadataStageDoesNotSaveCredentials)
{
    auto originalKeys = keys(); SelectAiModelDialog dialog(nullptr); ASSERT_TRUE(dialog.load(nullptr));
    ASSERT_TRUE(QFile::remove(global->aimodels_json_path())); ASSERT_TRUE(QDir().mkdir(global->aimodels_json_path()));
    EXPECT_FALSE(dialog.save(nullptr)); EXPECT_EQ(keys(), originalKeys);
}

TEST_F(ModelSettings, ClosingDialogCancelsOutstandingRequestsWithoutSaving)
{
    for (auto slot : {"on_pushButton_test_hello_clicked", "on_pushButton_query_models_clicked"}) {
        const auto before = models();
        QTcpServer server;
        ASSERT_TRUE(server.listen(QHostAddress::LocalHost));
        SelectAiModelDialog dialog(nullptr, 3);
        bool returned = false, received = false;
        QObject::connect(&server, &QTcpServer::newConnection, &dialog, [&] {
            auto *socket = server.nextPendingConnection();
            QObject::connect(socket, &QTcpSocket::readyRead, &dialog, [&, socket] {
                socket->readAll();
                received = true;
                EXPECT_TRUE(returned);
                dialog.reject();
            });
        });
        QElapsedTimer timer;
        timer.start();
        ASSERT_EQ(run(dialog, [&](auto &d) {
            widget<QLineEdit>(d, "lineEdit_endpoint_url")->setText("http://127.0.0.1:" + QString::number(server.serverPort()) + "/v1");
            EXPECT_TRUE(QMetaObject::invokeMethod(&d, slot));
            returned = true;
        }), QDialog::Rejected);
        EXPECT_TRUE(received);
        EXPECT_LT(timer.elapsed(), 2000);
        QApplication::processEvents();
        EXPECT_FALSE(dialog.findChild<QMessageBox *>());
        EXPECT_FALSE(dialog.findChild<QProgressDialog *>());
        EXPECT_EQ(models(), before);
    }
}
