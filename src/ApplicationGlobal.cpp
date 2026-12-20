#include "ApplicationGlobal.h"
#include "AvatarLoader.h"
#include "IncrementalSearchHelper.h"
#include "Logger.h"
#include "MainWindow.h"
#include "MemoryReader.h"
#include "SimpleQtIO.h"
#include "TraceEventWriter.h"
#include "ai/GenerativeAI.h"
#include "gzip.h"
#include "inet/webclient.h"
#include "main.h"
#include <QApplication>
#include <QBuffer>
#include <QDebug>
#include <QFileIconProvider>
#include <QFontDatabase>
#include <QListWidgetItem>
#include <QMessageBox>
#include <QThread>
#include <SecureStoreGUI.h>
#include <common/joinpath.h>
#include <common/misc.h>
#include <memory>
#include "localvault/src/app/BackendSelector.h"
#include "localvault/src/gui/SecureStoreGUI.h"

namespace ver {
#include "../version.c"

#include "TraceEventItem.h"
}

struct ApplicationGlobal::Private {
	TraceEventWriter trace_event_logger;
};

ApplicationGlobal::ApplicationGlobal()
	: m(new Private)
{
	webcx_ = std::make_unique<WebContext>();
	webcx()->set_http_version(WebClient::HTTP_1_0);
	
	avatar_loader_ = std::make_unique<AvatarLoader>();
}

ApplicationGlobal::~ApplicationGlobal()
{
	close_trace_logger();
	delete m;
}

int ApplicationGlobal::copyright_year()
{
	return ver::copyright_year;
}

const char *ApplicationGlobal::product_version()
{
	return ver::product_version;
}

const char *ApplicationGlobal::source_revision()
{
	return ver::source_revision;
}

QFont ApplicationGlobal::textFont()
{
	QFont font;
	if (appsettings.fixed_font.custom) {
		font = QFont(appsettings.fixed_font.font_name, appsettings.fixed_font.size);
	} else {
#ifdef Q_OS_WIN
		// WindowsのFixedFontは漢字と英数字が別フォントの合字なので使えない
		QFont font("Noto Sans Mono CJK JP", 9);
#else
		font = QFontDatabase::systemFont(QFontDatabase::FixedFont);
		font.setPointSize(appsettings.fixed_font.size);
#endif
	}
	return font;
}

void ApplicationGlobal::open_trace_logger()
{
	if (global->appsettings.enable_trace_log) {
		QString dir;
		if (global->appsettings.use_custom_log_dir) {
			dir = global->appsettings.custom_log_dir;
		} else {
			dir = global->log_dir;
		}
		m->trace_event_logger.open(dir);
	}
}

void ApplicationGlobal::close_trace_logger()
{
	m->trace_event_logger.close();
}

void ApplicationGlobal::restart_trace_logger()
{
	close_trace_logger();
	open_trace_logger();
}

void ApplicationGlobal::put_trace_event(TraceEventItem const &event)
{
	m->trace_event_logger.put(event);
}

GitContext ApplicationGlobal::gcx()
{
	GitContext gcx;
	gcx.git_command = appsettings.git_command.toStdString();
	gcx.ssh_command = appsettings.ssh_command.toStdString();
	return gcx;
}

// QApplicationが構築された後に実行する
void ApplicationGlobal::selftest()
{
	// filetypeライブラリの基本的な動作をテスト
	
	{ // test "Hello, world" filetype registration
		QByteArray ba("Hello, world", 12);
		auto mime = mimetype_by_data(ba.data(), ba.size());
		if (mime != "text/plain") {
			qDebug() << "Failed to register \"Hello, world\" filetype: "
					 << QString::fromStdString(mime) << " expected text/plain";
		}
	}
	
	{ // test digits.png filetype registration
		QFile file(":/image/digits.png");
		(void)file.open(QFile::ReadOnly);
		QByteArray ba = file.readAll();
		auto mime = mimetype_by_data(ba.data(), ba.size());
		if (mime != "image/png") {
			qDebug() << "Failed to register digits.png filetype: "
					 << QString::fromStdString(mime) << " expected image/png";
		}
	}
	
	// インクリメンタル検索ライブラリを初期化

	if (!global->incremental_search) {
		logprintf(LOG_DEFAULT, "IncrementalSearchPlugin is not loaded. This may cause some features to not work properly.");
	} else {
		try {
			if (0) { // main関数でプラグインをロードしたときにopenしているはずなので、ここではopenしない。
				if (!global->incremental_search->open()) {
					throw QString("Failed to load dictionary for IncrementalSearchPlugin. This may cause some features to not work properly.");
				}
			}
			std::string s = global->incremental_search->convertRomajiToKatakana("wagahaihanekodearu");
			if (s != "ワガハイハネコデアル") {
				throw QString("Failed to convert romaji to katakana: ") + QString::fromStdString(s);
			}
			IncrementalSearchFilter filter = global->incremental_search->makeFilter("neko");
			incrementalsearch::Result r = global->incremental_search->match("吾輩は猫である", filter);
			if (!r) {
				throw QString("Failed to match romaji filter with IncrementalSearchPlugin. Expected match, got no match.");
			}
			if (!(r.parts.size() == 3)) {
				throw QString("Failed to match romaji filter with IncrementalSearchPlugin. Expected 3 parts, got " + QString::number(r.parts.size()));
			}
			if (!(r.parts[0].text == "吾輩は" && !r.parts[0].match)) {
				throw QString("Failed to match romaji filter with IncrementalSearchPlugin. Expected part 0 to be \"吾輩は\", got \"" + toQString(r.parts[0].text) + "\"");
			}
			if (!(r.parts[1].text == "猫" && r.parts[1].match)) {
				throw QString("Failed to match romaji filter with IncrementalSearchPlugin. Expected part 1 to be \"猫\", got \"" + toQString(r.parts[1].text) + "\"");
			}
			if (!(r.parts[2].text == "である" && !r.parts[2].match)) {
				throw QString("Failed to match romaji filter with IncrementalSearchPlugin. Expected part 2 to be \"である\", got \"" + toQString(r.parts[2].text) + "\"");
			}
			{
				IncrementalSearchFilter filter = global->incremental_search->makeFilter("toukyouto");
				incrementalsearch::Result r = global->incremental_search->match("東京都", filter);
				if (!r) {
					throw QString("Failed to match romaji filter with IncrementalSearchPlugin. Expected match, got no match.");
				}
			}
			{
				std::string s;
				s = global->incremental_search->convertRomajiToKatakana("kona");
				if (s != "コナ") {
					throw QString("Failed to convert romaji to katakana: ") + QString::fromStdString(s);
				}
				s = global->incremental_search->convertRomajiToKatakana("konna");
				if (s != "コンア") {
					throw QString("Failed to convert romaji to katakana: ") + QString::fromStdString(s);
				}
				s = global->incremental_search->convertRomajiToKatakana("konnna");
				if (s != "コンナ") {
					throw QString("Failed to convert romaji to katakana: ") + QString::fromStdString(s);
				}
				s = global->incremental_search->convertRomajiToKatakana("konnnya");
				if (s != "コンニャ") {
					throw QString("Failed to convert romaji to katakana: ") + QString::fromStdString(s);
				}
			}				
		} catch (QString const &e) {
			qDebug() << e;
		}
	}

	// グローバル画像リソースの読み込み

	graphics = std::make_unique<Graphics>();
	{ // load graphic resources
		QFileIconProvider icons;
		graphics->folder_icon = QIcon(":/image/folder.png");;//icons.icon(QFileIconProvider::Folder);
		graphics->repository_icon = QIcon(":/image/repository.png");
		graphics->signature_good_icon = QIcon(":/image/signature-good.png");
		graphics->signature_bad_icon = QIcon(":/image/signature-bad.png");
		graphics->signature_dubious_icon = QIcon(":/image/signature-dubious.png");
		graphics->transparent_pixmap = QPixmap(":/image/transparent.png");
		graphics->small_digits.load(":/image/digits.png");
	}
}

void ApplicationGlobal::writeLog(const std::string_view &str)
{
	if (!mainwindow) return;
	mainwindow->emitWriteLog(str, LogChannel::Default);
}

void ApplicationGlobal::writeLog(const QString &str)
{
	if (!mainwindow) return;
	mainwindow->emitWriteLog(str, LogChannel::Default);
}

std::shared_ptr<AbstractInetClient> ApplicationGlobal::inet_client()
{
	std::shared_ptr<AbstractInetClient> http;
#ifdef USE_LIBCURL
	http = std::make_shared<CurlClient>(&global->curlcx);
#else
	http = std::make_shared<WebClient>(global->webcx());
#endif
	return http;
}

IncrementalSearchFilter ApplicationGlobal::makeIncrementalSearchFilter(std::string const &filtertext)
{
	if (!incremental_search) {
		// maybe the plugin is not loaded
		return {};
	}
	return incremental_search->makeFilter(filtertext);
}

bool ApplicationGlobal::isMainThread()
{
	return QThread::currentThread() == QCoreApplication::instance()->thread();
}

QString ApplicationGlobal::aimodels_json_path() const
{
	return app_secret_config_dir / "aimodels.json";
}

//

QString ApplicationGlobal::vault_schema() const
{
	return "jp.soramimi.GenerativeAI";
}

void ApplicationGlobal::resetVault()
{
	vault_ = std::make_unique<localvault::VaultWithBackend>();
}

localvault::Vault *ApplicationGlobal::unlockVault(QWidget *parent, bool setup)
{
	// Q_ASSERT(global->vault_);
	if (!global->vault_) {
		global->resetVault();
	}
	if (!global->vault_->vault) {
		QString confdir = global->app_secret_config_dir;
		QString schema = global->vault_schema();
		
		localvault::StoragePreference storagePref =
			global->vault_backend_kind == localvault::BackendKind::File
				? localvault::StoragePreference::FileOnly
				: localvault::StoragePreference::PreferSystem;
		localvault::SecureStoreGUI store(parent, storagePref);
		
		*global->vault_ = store.execUnlock(confdir, schema, setup);
		if (!global->vault_) {
			QMessageBox::critical(parent, QApplication::tr("Vault Error"), QApplication::tr("Failed to unlock the Vault. Please check your Vault configuration."));
			return nullptr;
		}
	}
	return global->vault_->vault.get();
}

void ApplicationGlobal::destroyVault()
{
	if (vault_ && vault_->vault) {
		vault_->vault->destroy();
	}
	vault_ = {};
	
	QString confdir = global->app_secret_config_dir;
	QString schema = global->vault_schema();
	
	auto dir = localvault::SecureStoreGUI::QStringToPath(confdir);
	localvault::BackendSelector sel(dir, schema.toStdString(), localvault::SecureStoreGUI::EMK_KEY);
	sel.forget();
}

bool ApplicationGlobal::load_api_keys(QWidget *parent, AiApiKeys *apikeys)
{
	*apikeys = {};
	
	auto *vault = global->unlockVault(parent);
	if (!vault) return false;
	
	return apikeys->load(vault);
}

bool ApplicationGlobal::save_api_keys(QWidget *parent, const AiApiKeys &apikeys)
{
	auto *vault = global->unlockVault(parent);
	if (!vault) return false;
	
	return const_cast<AiApiKeys &>(apikeys).save(vault);
}

//

void GlobalSetOverrideWaitCursor()
{
	QApplication::setOverrideCursor(Qt::WaitCursor);
}

void GlobalRestoreOverrideCursor()
{
	QApplication::restoreOverrideCursor();
}

#ifndef APP_GUITAR
GenerativeAI::Credential ApplicationGlobal::get_ai_credential(GenerativeAI::Model const &model)
{
	GenerativeAI::Credential cred;
	GenerativeAI::ProviderInfo const *provider = GenerativeAI::provider_info(model.provider_id()); // 絶対に非nullptrを返す
	Q_ASSERT(provider);
	std::string symbol = provider->env_name;
	if (symbol.empty()) return {};
	
	auto opt = global->appsettings.ai_api_keys.get_api_key(symbol);
	if (opt && opt->from == AiApiKeys::KeyFrom::LocalSecret) {
		cred.api_key = misc::trimmed(opt->api_key);
	} else if (!symbol.empty()) {
		char const *env = std::getenv(symbol.c_str());
		if (env) {
			cred.api_key = env;
		}
	}

	return cred;
}
#endif

std::string ApplicationGlobal::mimetype_by_data(char const *data, size_t size)
{
	return file_type_detector->detect(data, size).mimetype.toStdString();
}

std::string ApplicationGlobal::mimetype_by_data(QByteArray const &ba)
{
	return mimetype_by_data(ba.data(), ba.size());
}

std::string ApplicationGlobal::mimetype_by_data(std::vector<char> const &ba)
{
	return mimetype_by_data(ba.data(), ba.size());
}

std::string ApplicationGlobal::mimetype_by_file(char const *path)
{
	return file_type_detector->detect(path).mimetype.toStdString();
}

std::string ApplicationGlobal::mimetype_by_file(const std::string &path)
{
	return mimetype_by_file(path.c_str());
}


QString AccountProfile::text() const
{
	return QString("%1 <%2>").arg(name).arg(email);
}

AccountProfile::operator bool() const
{
	return misc::isValidMailAddress(email.toStdString());
}
