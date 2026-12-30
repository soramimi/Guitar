
#ifndef APPLICATIONGLOBAL_H
#define APPLICATIONGLOBAL_H

#include "ApplicationSettings.h"
// #include "AvatarLoader.h"
#include "GitTypes.h"
#include <inet/webclient.h>
#include <subprojects/QtDarkStyle/DarkStyleInterface.h>
#include <subprojects/FileTypePlugin/src/FileType.h>
#include <subprojects/IncrementalSearchPlugin/src/IncrementalSearchFilter.h>

#ifdef USE_LIBCURL
#include <inet/curlclient.h>
#endif

class IncrementalSearch;
class OnePassword;

namespace localvault {
class VaultWithBackend;
}

class AvatarLoader;

#ifdef APP_GUITAR
#include "Theme.h"
#endif

class MainWindow;
class QListWidgetItem;
struct TraceEventItem;

struct AccountProfile {
	QString email;
	QString name;
	AccountProfile() = default;
	AccountProfile(QString const &email, QString const &name)
		: email(email)
		, name(name)
	{
	}
	QString text() const;
	explicit operator bool () const;
};

class ApplicationGlobal : public ApplicationBasicData {
private:
	struct Private;
	Private *m;
public:
	ApplicationGlobal();
	~ApplicationGlobal();
	
	int copyright_year();
	
	char const *product_version();
	
	char const *source_revision();
	
	GitSessionOption gitopt;
	MainWindow *mainwindow = nullptr;
	bool start_with_shift_key = false;
	QString language_id;
	QString theme_id;
	QString profiles_xml_path;
	QColor panel_bg_color;
#ifdef APP_GUITAR
	ThemePtr theme;
#endif
	
	QFont textFont();
	
#ifdef UNSAFE_ENABLED
	bool unsafe_enabled = false;
#endif
	
#ifdef APP_GUITAR
	struct Graphics {
		QIcon repository_icon;
		QIcon folder_icon;
		QIcon signature_good_icon;
		QIcon signature_dubious_icon;
		QIcon signature_bad_icon;
		QPixmap transparent_pixmap;
		QPixmap small_digits;
	};
	std::unique_ptr<Graphics> graphics;
#endif
	
	GitContext gcx();
	
	ApplicationSettings appsettings;
	
#ifdef USE_LIBCURL
	CurlContext curlcx;
#else
	// WebContext webcx = {WebClient::HTTP_1_0};
	std::unique_ptr<WebContext> webcx_;
	WebContext *webcx()
	{
		return webcx_.get();
	}
#endif
	
	
	std::unique_ptr<AvatarLoader> avatar_loader_;
	AvatarLoader *avatar_loader()
	{
		return avatar_loader_.get();
		
	}
	
	std::vector<AccountProfile> account_profiles;
	
	void selftest();
	
	void open_trace_logger();
	void close_trace_logger();
	void restart_trace_logger();
	void put_trace_event(TraceEventItem const &event);
	
	void writeLog(const std::string_view &str);
	void writeLog(const QString &str);
	
	constexpr static std::string_view prefix_chg = "(chg) ";
	constexpr static std::string_view prefix_cpy = "(cpy) ";
	constexpr static std::string_view prefix_ren = "(ren) ";
	constexpr static std::string_view prefix_add = "(add) ";
	constexpr static std::string_view prefix_del = "(del) ";
	constexpr static std::string_view prefix_unmerged = "(unmerged) ";
	// constexpr static std::string_view prefix_empty = "() ";
	
	std::shared_ptr<AbstractInetClient> inet_client();
	
	std::shared_ptr<DarkStyle> darkstyle;
	
	std::shared_ptr<IncrementalSearch> incremental_search;
	IncrementalSearchFilter makeIncrementalSearchFilter(const std::string &filtertext);
	QString incremental_search_text;
	
	std::shared_ptr<FileType> file_type_detector;
	std::string mimetype_by_data(const char *data, size_t size);
	std::string mimetype_by_data(const QByteArray &ba);
	std::string mimetype_by_data(std::vector<char> const &ba);
	std::string mimetype_by_file(const char *path);
	std::string mimetype_by_file(std::string const &path);
	
	std::shared_ptr<OnePassword> onepassword;

#ifndef APP_GUITAR
	GenerativeAI::Credential get_ai_credential(const GenerativeAI::Model &model);
#endif
	
	static bool isMainThread();
	
	bool isUnsafeEnabled() const
	{
#ifdef UNSAFE_ENABLED
		return unsafe_enabled;
#else
		return false;
#endif
	}
	
	bool isAiEnabled() const
	{
		return appsettings.generate_commit_message_with_ai;
	}
	
	QString aimodels_json_path() const;
	
	localvault::BackendKind vault_backend_kind = localvault::BackendKind::File;
	QString vault_schema() const;
	std::unique_ptr<localvault::VaultWithBackend> vault_;
	void resetVault();
	localvault::Vault *unlockVault(QWidget *parent, bool setup = true);
	void destroyVault();
	
	static bool load_api_keys(QWidget *parent, AiApiKeys *apikeys);
	static bool save_api_keys(QWidget *parent, const AiApiKeys &apikeys);
	
};

void GlobalSetOverrideWaitCursor();
void GlobalRestoreOverrideCursor();

#define ASSERT_MAIN_THREAD() Q_ASSERT(ApplicationGlobal::isMainThread())

extern ApplicationGlobal *global;

#endif // APPLICATIONGLOBAL_H
