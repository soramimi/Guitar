
#include "Git.h"
#include "GitBasicSession.h"
#include "GitCommitItem.h"
#include "GitDiff.h"
#include "Profile.h"
#include <AbstractProcess.h>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QProcess>
#include <QString>
#include <common/fmt.h>
#include <common/joinpath.h>
#include <common/misc.h>
#include <common/npos.h>
#include <common/q/helper.h>
#include <common/qmisc.h>
#include <common/str.h>
#include <common/toi.h>
#include <future>

#ifdef _WIN32
#include <QDir>
#include <QFileInfo>
using Dir = QDir;
using FileInfo = QFileInfo;
#else
#include <common/q/Dir.h>
#include <common/q/FileInfo.h>

#define QS std::string
#endif

void GitCommitItem::setParents(std::vector<std::string> const &list)
{
	parent_ids.clear();
	for (std::string const &id : list) {
		parent_ids.push_back(GitHash(id));
	}
}

Git::Git()
{
}

Git::Git(const GitContext &cx, std::string const &repodir, const std::string &submodpath, const std::string &sshkey)
{
	_init(cx);
	setWorkingRepositoryDir(repodir, sshkey);
	setSubmodulePath(submodpath);
}

void Git::clearCommandCache()
{
	session_->clearCommandCache();
}

void Git::clearObjectCache()
{
	session_->clearObjectCache();
}

void Git::_init(GitContext const &cx)
{
	session_ = cx.connect();
}

void Git::setWorkingRepositoryDir(std::string const &repo, std::string const &sshkey)
{
	gitinfo().working_repo_dir = repo;
	gitinfo().ssh_key_override = sshkey;
}

void Git::setSubmodulePath(std::string const &submodpath)
{
	gitinfo().submodule_path = submodpath;
}

std::string const &Git::sshKey() const
{
	return gitinfo().ssh_key_override;
}

void Git::setSshKey(const std::string &sshkey)
{
	gitinfo().ssh_key_override = sshkey;
}

std::string Git::status()
{
	auto result = git("status");
	return resultStdString(result);
}

std::vector<char> Git::toByteArray(std::optional<GitResult> const &var) const
{
	if (var) return var->output();
	return {};
}

std::string Git::resultStdString(std::optional<GitResult> const &var) const
{
	if (!var) return {};
	auto const &v = var->output();
	if (v.empty()) return {};
	return std::string(v.data(), v.size());
}

#ifdef USE_QT
QString Git::resultQString(std::optional<GitResult> const &var) const
{
	if (var) {
		auto v = toByteArray(var);
		return QString::fromUtf8(v.data(), v.size());
	} else {
		return {};
	}
}
#endif

std::string Git::errorMessage(std::optional<GitResult> const &var) const
{
	if (!var) return {};
	return var->error_message();
}

bool Git::isValidWorkingCopy(std::string const &dir) const
{
	return session_->isValidWorkingCopy(dir);
}

bool Git::isValidWorkingCopy() const
{
	return isValidWorkingCopy(workingDir());
}

bool GitBasicSession::isValidWorkingCopy(const std::string &dir) const
{
	if (!dir.empty()) {
		if (FileInfo((QS)dir).isDir()) {
			std::string gitdir = dir / ".git";
			FileInfo info((QS)gitdir);
			if (info.isFile()) { // submodule?
				QFile file(QString::fromStdString(gitdir));
				if (file.open(QFile::ReadOnly)) {
					QString line = QString::fromUtf8(file.readLine());
					if (line.startsWith("gitdir:")) {
						return true;
					}
				}
			} else if (info.isDir()) { // regular dir
				if (FileInfo((QS)gitdir).isDir()) {
					if (FileInfo((QS)gitdir / "config").isFile()) { // git repository
						return true;
					}
				}
			}
		}
	}

	return false;
}

std::string Git::version()
{
	auto result = git_nochdir("--version", nullptr);
	return (std::string)misc::trimmed(resultStdString(result));
}

bool Git::init()
{
	bool ok = false;
	Dir cwd = Dir::current();
	std::string dir = workingDir();
	if (Dir::setCurrent((QS)dir)) {
		std::string gitdir = dir / ".git";
		if (!FileInfo((QS)gitdir).isDir()) {
			git_nochdir("init", nullptr);
			if (FileInfo((QS)gitdir).isDir()) {
				ok = true;
			}
		}
		Dir::setCurrent(cwd.path());
	}
	return ok;
}

GitHash Git::rev_parse(const std::string &name)
{
	std::string cmd = fmt("rev-parse --verify --end-of-options %s")(quoted_text(name));
	GitSessionOption opt;
	opt.use_cache = true;
	auto result = exec_git(cmd, opt);
	if (result) {
		return GitHash(misc::trimmed(resultStdString(result)));
	}
	return {};
}

std::vector<GitTag> Git::tags()
{
	std::vector<GitTag> list;
	auto result = git("show-ref");
	std::vector<std::string> lines = (misc::strlist)misc::splitLinesV(resultStdString(result));
	for (std::string const &line : lines) {
		std::vector<std::string_view> l = misc::splitWords(line);
		if (l.size() >= 2) {
			std::string id{l[0]};
			std::string ref{l[1]};
			if (GitHash::isValidID(id) && misc::starts_with(ref, "refs/tags/")) {
				GitTag t;
				t.name = ref.substr(10);
				t.id = GitHash(id);
				list.push_back(t);
			}
		}
	}
	return list;
}

bool Git::tag(std::string const &name, GitHash const &id)
{
	std::string cmd = "tag %s %s";
	cmd = fmt(cmd)(quoted_text(name))(id.toString());
	return (bool)git(cmd);
}

bool Git::delete_tag(std::string const &name, bool remote)
{
	std::string cmd = "tag --delete %s";
	cmd = fmt(cmd)(quoted_text(name));
	git(cmd);

	if (remote) {
		std::string cmd = "push --delete origin %s";
		cmd = fmt(cmd)(quoted_text(name));
		git(cmd);
	}

	return true;
}

static std::string git_diff_command(GitDiffOption const &opt)
{
	std::string cmd = "diff --full-index -a";
	if (opt.ignore_space_change) {
		cmd += " --ignore-space-change";
	}
	return cmd;
}

std::string Git::diff(std::string const &old_id, std::string const &new_id, GitDiffOption const &opt)
{
	std::string cmd = git_diff_command(opt) + fmt(" %s %s")(old_id)(new_id).str();
	auto result = git(cmd);
	return resultStdString(result);
}

std::string Git::diff_file(std::string const &old_path, std::string const &new_path, const GitDiffOption &opt)
{
	std::string cmd = git_diff_command(opt) + fmt(" -- %s %s")(quoted_text(old_path))(quoted_text(new_path)).str();
	auto result = git(cmd);
	return resultStdString(result);
}

std::string Git::diff_to_file(const std::string &old_id, const std::string &path, const GitDiffOption &opt)
{
	std::string cmd = git_diff_command(opt) + fmt(" %s -- %s")(old_id)(quoted_text(path)).str();
	auto result = git(cmd);
	return resultStdString(result);
}

std::vector<std::string> Git::diff_name_only_head()
{
	std::string cmd = "diff --name-only HEAD";
	auto result = git(cmd);
	std::string str = resultStdString(result);
	return (misc::strlist)misc::splitLinesV(str);
}

std::string Git::diff_full_index_head_file(std::string const &file)
{
	std::string cmd = "diff --full-index HEAD -- " + file;
	auto result = git(cmd);
	return resultStdString(result);
}

template <typename T> void remove_empty(std::vector<T> *v)
{
	auto end = std::remove_if(v->begin(), v->end(), [](T const &x){
		return x.empty();
	});
	v->erase(end, v->end());
}

std::vector<GitDiffRaw> Git::diff_raw(GitHash const &old_id, GitHash const &new_id)
{
	std::vector<GitDiffRaw> list;
	std::string cmd = fmt("diff --raw --abbrev=%s %s %s")(GIT_ID_LENGTH)(old_id.toString())(new_id.toString());
	auto result = git(cmd);
	std::string text = resultStdString(result);
	std::vector<std::string_view> lines = misc::splitLinesV(text);
	remove_empty(&lines);
	for (std::string_view const &line : lines) { // raw format: e.g. ":100644 100644 08bc10d... 18f0501... M  src/MainWindow.cpp"
		GitDiffRaw item;
		auto colon = line.find(':');
		auto tab = line.find('\t');
		if ((FOUND)colon && (FOUND)tab && colon < tab) {
			std::vector<std::string_view> header = misc::splitWords(line.substr(colon + 1, tab - colon - 1)); // コロンとタブの間の文字列を空白で分割
			if (header.size() >= 5) {
				std::vector<std::string_view> files = misc::split(line.substr(tab + 1), '\t'); // タブより後ろはファイルパス
				remove_empty(&files);
				if (!files.empty()) {
					item.a.id = (std::string)header[2];
					item.b.id = (std::string)header[3];
					item.a.mode = (std::string)header[0];
					item.b.mode = (std::string)header[1];
					item.state = (std::string)header[4];
					for (std::string_view const &file : files) {
						item.files.push_back(gitTrimPath((std::string)file));
					}
					list.push_back(item);
				}
			}
		}
	}
	return list;
}



std::string Git::getDefaultBranch()
{
	GitSessionOption opt;
	opt.chdir = false;
	auto result = exec_git("config --global init.defaultBranch", opt);
	return (std::string)misc::trimmed(resultStdString(result));
}

void Git::setDefaultBranch(std::string const &branchname)
{
	GitSessionOption opt;
	opt.chdir = false;
	std::string cmd = "config --global init.defaultBranch %s";
	cmd = fmt(cmd)(quoted_text(branchname));
	exec_git(cmd, opt);
}

void Git::unsetDefaultBranch()
{
	GitSessionOption opt;
	opt.chdir = false;
	exec_git("config --global --unset init.defaultBranch", opt);
}

std::string Git::getCurrentBranchName()
{
	if (isValidWorkingCopy()) {
		auto result = git("rev-parse --abbrev-ref HEAD");
		std::string s{misc::trimmed(resultStdString(result))};
		if (!s.empty() && !misc::starts_with(s, "fatal:") && !(FOUND)s.find(' ')) {
			return s;
		}
	}
	return {};
}

std::vector<std::string> Git::getUntrackedFiles()
{
	std::vector<std::string> files;
	std::vector<GitFileStatus> stats = status_s_u();
	for (GitFileStatus const &s : stats) {
		if (s.code() == GitFileStatus::Code::Untracked) {
			files.push_back(s.path1());
		}
	}
	return files;
}

void Git::parseAheadBehind(std::string const &s, GitBranch *b)
{
	char const *begin = s.c_str();
	char const *end = begin + s.size();
	char const *ptr = begin;

	auto NCompare = [](char const *a, char const *b, size_t n){
		for (size_t i = 0; i < n; i++) {
			if (*a < (unsigned char)*b) return false;
			if (*a > (unsigned char)*b) return false;
			if (!*a) break;
			a++;
			b++;
		}
		return true;
	};

	auto SkipSpace = [&](){
		while (ptr < end && std::isspace((unsigned char)*ptr)) {
			ptr++;
		}
	};

	auto GetNumber = [&](){
		int n = 0;
		while (ptr < end && std::isdigit((unsigned char)*ptr)) {
			n = n * 10 + (*ptr - '0');
			ptr++;
		}
		return n;
	};

	if (*ptr == '[') {
		ptr++;
		char const *e = nullptr;
		int n;
		for (n = 0; ptr + n < end; n++) {
			if (ptr[n] == ']') {
				e = ptr + n;
				break;
			}
		}
		if (e) {
			end = e;
			while (1) {
				if (NCompare(ptr, "ahead ", 6)) {
					ptr += 6;
					SkipSpace();
					b->ahead = GetNumber();
				} else if (NCompare(ptr, "behind ", 7)) {
					ptr += 7;
					SkipSpace();
					b->behind = GetNumber();
				} else {
					char c = 0;
					if (ptr < end) {
						c = *ptr;
					}
					if (c == 0) break;
					ptr++;
				}
			}
		}
	}
}

std::vector<GitBranch> Git::branches()
{
	PROFILE;

	struct BranchItem {
		GitBranch branch;
		std::string alternate_name;
	};
	std::vector<BranchItem> branches;
	auto result = git(fmt("branch -vv -a --abbrev=%s")(GIT_ID_LENGTH));
	std::string s = resultStdString(result);

	std::vector<std::string> lines = (misc::strlist)misc::splitLinesV(s);
	for (std::string const &line : lines) {
		if (line.size() > 2) {
			std::string name;
			std::string text = line.substr(2);
			size_t pos = 0;
			if (misc::starts_with(text, '(')) {
				int paren = 1;
				for (size_t i = 1; i < text.size(); i++) {
					if (text[i] == '(') {
						paren++;
					} else if (text[i] == ')') {
						if (paren > 0) {
							paren--;
							if (paren == 0) {
								pos = i;
								break;
							}
						}
					}
				}
				if (pos > 1) {
					name = text.substr(1, pos - 1);
					pos++;
				}
			} else {
				while (pos < text.size() && !isspace((unsigned char)text[pos])) {
					pos++;
				}
				name = text.substr(0, pos);
			}
			if (!name.empty()) {
				while (pos < text.size() && isspace((unsigned char)text[pos])) {
					pos++;
				}
				text = text.substr(pos);

				BranchItem item;

				if (misc::starts_with(name, "HEAD detached at ")) {
					item.branch.flags |= GitBranch::HeadDetachedAt;
					name = name.substr(17);
				}

				if (misc::starts_with(name, "HEAD detached from ")) {
					item.branch.flags |= GitBranch::HeadDetachedFrom;
					name = name.substr(19);
				}

				if (misc::starts_with(name, "remotes/")) {
					name = name.substr(8);
					auto i = name.find('/');
					if ((FOUND)i && i > 0) {
						item.branch.remote = name.substr(0, i);
						name = name.substr(i + 1);
					}
				}

				item.branch.name = name;

				if (misc::starts_with(text, "-> ")) {
					item.alternate_name = text.substr(3);
				} else {
					auto i = text.find(' ');
					if (i == GIT_ID_LENGTH) {
						item.branch.id = GitHash(text.substr(0, GIT_ID_LENGTH));
					}
					while (i < text.size() && isspace((unsigned char)text[i])) {
						i++;
					}
					text = text.substr(i);
					parseAheadBehind(text, &item.branch);
				}

				if (misc::starts_with(line, '*')) {
					item.branch.flags |= GitBranch::Current;
				}

				branches.push_back(item);
			}
		}
	}

	std::vector<GitBranch> ret;

	for (size_t i = 0; i < branches.size(); i++) {
		BranchItem *b = &branches[i];
		if (b->alternate_name.empty()) {
			ret.push_back(b->branch);
		} else {
			for (size_t j = 0; j < branches.size(); j++) {
				if (j != i) {
					if (branches[j].branch.name == b->alternate_name) {
						b->branch.id = branches[j].branch.id;
						ret.push_back(b->branch);
						break;
					}
				}
			}
		}
	}

	return ret;
}

static DateTime parseDateTime(char const *s)
{
	// int year, month, day, hour, minute, second;
	// if (sscanf(s, "%d-%d-%d %d:%d:%d"
	// 		   , &year
	// 		   , &month
	// 		   , &day
	// 		   , &hour
	// 		   , &minute
	// 		   , &second
	// 		   ) == 6) {
	// 	return QDateTime(QDate(year, month, day), QTime(hour, minute, second));
	// }
	// return {};
	return DateTime::parseDateTime(s);
}

std::optional<GitCommitItem> Git::parseCommit(std::vector<char> const &ba)
{
	std::vector<std::string_view> lines = misc::splitLinesV(ba);
	
	while (!lines.empty() && lines[lines.size() - 1].empty()) {
		lines.pop_back();
	}
	
	GitCommitItem out;
	
	bool gpgsig = false;
	bool message = false;
	for (size_t i = 0; i < lines.size(); i++) {
		std::string_view const &line = lines[i];
		if (line.empty()) {
			i++;
			for (; i < lines.size(); i++) {
				std::string_view const &line = lines[i];
				if (!out.message.empty()) {
					out.message += '\n';
				}
				out.message += line;
			}
			break;
		}
		if (gpgsig) {
			if (line[0] == ' ') {
				std::string_view s = line.substr(1);
				out.gpgsig += std::string(s) + '\n';
				if (s == "-----END PGP SIGNATURE-----") {
					gpgsig = false;
				}
			}
			continue;
		}
		if (line.empty()) {
			message = true;
			continue;
		}
		if (message) {
			if (!out.message.empty()) {
				out.message += '\n';
			}
			out.message += std::string(line);
		}
		
		auto Starts = [&](char const *key, std::string_view *out){
			for (size_t i = 0; i < line.size(); i++) {
				if (line[i] == ' ' && key[i] == 0) {
					*out = line.substr(i + 1);
					return true;
				}
				if (line[i] != key[i]) break;
			}
			return false;
		};
		
		std::string_view val;
		if (Starts("tree", &val)) {
			out.tree = GitHash(val);
		} else if (Starts("parent", &val)) {
			out.parent_ids.push_back(GitHash(val));
		} else if (Starts("author", &val)) {
			std::vector<std::string_view> arr = misc::splitWords(val);
			size_t n = arr.size();
			if (n >= 4) {
				out.commit_date = DateTime::fromSecsSinceEpoch(toi<long long>(arr[n - 2]));
				out.email = std::string(arr[n - 3]);
				if (misc::starts_with(out.email, '<') && misc::ends_with(out.email, '>')) {
					size_t m = out.email.size();
					out.email = out.email.substr(1, m - 2);
				}
				for (size_t i = 0; i < n - 3; i++) {
					if (!out.author.empty()) {
						out.author += ' ';
					}
					out.author += std::string(arr[i]);
				}
			}
		} else if (Starts("commiter", &val)) {
			// nop
		} else if (Starts("gpgsig", &val)) {
			if (val == "-----BEGIN PGP SIGNATURE-----") {
				out.has_gpgsig = true;
				out.gpgsig.append(std::string(val));
				gpgsig = true;
			}
		}
	}
	
	if (!out.tree.isValid()) return std::nullopt;
	
	return out;
}

std::optional<GitCommitItem> Git::parseCommitItem(std::string const &line)
{
	auto i = line.find("##");
	if ((FOUND)i && i > 0) {
		GitCommitItem item;
		std::string sign_fp; // 署名フィンガープリント
		item.message = QS(line.substr(i + 2));
		std::string s{line.substr(0, i)};
		std::vector<std::string_view> atts = misc::split(s, '#');
		for (std::string_view const &s : atts) {
			auto j = s.find(':');
			if ((FOUND)j && j > 0) {
				auto key = s.substr(0, j);
				auto val = s.substr(j + 1);
				if (key == "id") {
					item.commit_id = GitHash(val);
				} else if (key == "gpg") { // %G? 署名検証結果
					item.sign.verify = val[0];
				} else if (key == "key") { // %GF 署名フィンガープリント
					sign_fp = (std::string)val;
				} else if (key == "trust") {
					item.sign.trust = (QS)val;
				} else if (key == "parent") {
					std::vector<std::string> list;
					auto vec = misc::splitWords(val);
					for (std::string_view const &v : vec) {
						if (!v.empty()) {
							list.push_back((std::string)v);
						}
					}
					item.setParents(list);
				} else if (key == "author") {
					item.author = (QS)val;
				} else if (key == "mail") {
					item.email = (QS)val;
				} else if (key == "date") {
					item.commit_date = parseDateTime(std::string(val).c_str());
				}
			}
		}
		if (!sign_fp.empty()) {
			item.sign.key_fingerprint = misc::hex_string_to_bin(sign_fp);
		}
		return item;
	}
	return std::nullopt;
}

/**
 * @brief コミットログを取得する
 * @param id コミットID
 * @param maxcount 最大アイテム数
 * @return
 */

GitCommitItemList Git::log_file(std::string const &path, int maxcount)
{
	PROFILE;

	std::vector<GitCommitItem> list;

	std::string cmd = "log --pretty=format:\"id:%H#gpg:%G?#parent:%P#author:%an#mail:%ae#date:%ci##%s\"";
	cmd += fmt(" --all -%d -- %s")(maxcount)(quoted_text(path));
	auto result = git_nolog(cmd, nullptr);

	if (result && result->exit_code() == 0) {
		std::string text{misc::trimmed(resultStdString(result))};
		std::vector<std::string> lines = (misc::strlist)misc::splitLinesV(text);
		for (std::string const &line : lines) {
			auto item = parseCommitItem(line);
			if (item) {
				list.push_back(*item);
			}
		}
	}

	return list;
}

GitCommitItemList Git::log_all(GitHash const &id, int maxcount)
{
	return log_file(id.toString(), maxcount);
}

std::vector<GitHash> Git::rev_list_all(GitHash const &id, int maxcount)
{
	std::vector<GitHash> items;

	std::string cmd = fmt("rev-list --all -%d %s")(maxcount)(id.toString());
	auto result = git_nolog(cmd, nullptr);

	if (result && result->exit_code() == 0) {
		auto &out = result->output();
		std::string_view v(out.data(), out.size());
		std::vector<std::string_view> lines = misc::splitLinesV(v);
		for (std::string_view const &line : lines) {
			GitHash hash(line);
			if (hash) {
				items.push_back(hash);
			}
		}
	}
	return items;
}

GitCommitItemList Git::log(int maxcount)
{
	return log_all({}, maxcount);
}

DateTime Git::repositoryLastModifiedTime()
{
	if (isValidWorkingCopy()) {
		auto result = git("log --format=%at --all -1");
		std::string s(resultStdString(result));
		DateTime dt = DateTime::fromSecsSinceEpoch(toi<uint64_t>(s));
		return dt;
	}
	return {};
}

std::optional<std::vector<GitFileItem>> Git::ls(const std::string &path)
{
	return session_->ls(path.c_str());
}

std::optional<std::vector<char>> Git::readfile(const std::string &path)
{
	return session_->readfile(path.c_str());
}

/**
 * @brief Git::log_signature
 * @param id コミットID
 * @return
 *
 * コミットに関連する署名情報を取得する
 */
std::optional<GitCommitItem> Git::log_signature(GitHash const &id)
{
	PROFILE;

	std::optional<GitCommitItem> ret;

	std::string cmd = "log -1 --show-signature --pretty=format:\"id:%H#gpg:%G?#key:%GF#sub:%GP#trust:%GT##%s\" ";
	cmd += id.toString();
	auto result = git_nolog(cmd, nullptr);
	if (result && result->exit_code() == 0) {
		auto splitLines = [&](std::string_view const &text){ // modified from misc::splitLines
			std::vector<std::string_view> list;
			char const *begin = text.data();
			char const *end = begin + text.size();
			char const *ptr = begin;
			char const *left = ptr;
			while (1) {
				int c = 0;
				if (ptr < end) {
					c = (unsigned char)*ptr;
				}
				if (c == '\n' /*|| c == '\r'*/ || c == 0) { // '\r'では分割しない（Windowsで git log の結果に単独の'\r'が現れることがある）
					auto v = misc::trimmed({left, size_t(ptr - left)}); // 行頭・行末の空白を除去
					list.push_back(v);
					if (c == 0) break;
					if (c == '\n') {
						ptr++;
					}
					left = ptr;
				} else {
					ptr++;
				}
			}
			return list;
		};

		std::string gpgtext;
		auto s = resultStdString(result);
		std::string_view text = misc::trimmed(s);
		std::vector<std::string_view> lines = splitLines(text);
		for (std::string_view const &line : lines) {
			if (misc::starts_with(line, "gpg:")) {
				if (!gpgtext.empty()) {
					gpgtext += '\n';
				}
				gpgtext += line;
			} else if (misc::starts_with(line, "Primary key fingerprint:")) {
				// nop
			} else if (misc::starts_with(line, "id:")) {
				std::optional<GitCommitItem> item = parseCommitItem(std::string(line));
				if (item) {
					item->sign.text = gpgtext;
					ret = item;
				}
			}
		}
	}

	return ret;
}

std::optional<GitCommitItem> Git::queryCommitItem(GitHash const &id)
{
	if (objectType(id) == GitObject::Type::COMMIT) {
		auto ba = cat_file(id);
		if (ba) {
			auto ret = parseCommit(*ba);
			if (ret) {
				ret->commit_id = id;
				return ret;
			}
		}
	}
	return std::nullopt;
}

GitCloneData Git::preclone(std::string const &url, std::string const &path)
{
	GitCloneData d;
	d.url = url;
	if (misc::ends_with(path, '/') || misc::ends_with(path, '\\')) {
		std::string name = misc::replace_backslash_to_slash(url);
		auto i = name.rfind('/');
		if ((FOUND)i) {
			name = name.substr(i + 1);
		}
		if (misc::ends_with(name, ".git")) {
			name = name.substr(0, name.size() - 4);
		}
		d.basedir = path;
		d.subdir = name;
	} else {
		FileInfo info((QS)path);
		d.basedir = (QS)info.dir().path();
		d.subdir = (QS)info.fileName();
	}
	return d;
}

bool Git::clone(GitCloneData const &data, AbstractPtyProcess *pty)
{
	std::string clone_to = data.basedir / data.subdir;
	gitinfo().working_repo_dir = misc::normalizePathSeparator(clone_to);

	std::optional<GitResult> var;
	Dir cwd = Dir::current();

	auto DoIt = [&](){
		std::string cmd = fmt("clone --recurse-submodules --progress -j%u %s %s")
						  (std::thread::hardware_concurrency())
						  (quoted_text(data.url))
						  (quoted_text(data.subdir));
		var = git_nochdir(cmd, pty);
	};

	if (pty) {
#ifdef _WIN32
		std::wstring dir = QString::fromStdString(data.basedir).toStdWString();
#else
		std::string dir = QString::fromStdString(data.basedir).toStdString();
#endif
		pty->set_change_dir(dir);
		DoIt();
	} else {
		if (Dir::setCurrent((QS)data.basedir)) {
			DoIt();
			Dir::setCurrent(cwd.path());
		}
	}

	return (bool)var;
}

std::string Git::submoduleURL(std::string const &path)
{
	std::string cmd = fmt("config --file .gitmodules %s")(quoted_text("submodule." + path + ".url"));
	auto result = git(cmd);
	if (result) {
		return std::string{misc::trimmed(resultStdString(result))};
	}
	return {};
}

std::vector<GitSubmoduleItem> Git::submodules()
{
	std::vector<GitSubmoduleItem> mods;

	auto result = git("submodule");
	QString text = resultQString(result);
	for (QString const &line : misc::splitLines(text)) {
		QString text = line;
		ushort c = text.utf16()[0];
		if (c == ' ' || c == '+' || c == '-') {
			text = text.mid(1);
		}
		QStringList words = misc::splitWords(text);
		if (words.size() >= 2) {
			GitSubmoduleItem submod;
			submod.id = GitHash(words[0].toStdString());
			submod.path = words[1].toStdString();
			if (GitHash::isValidID(submod.id)) {
				if (words.size() >= 3) {
					submod.refs = words[2].toStdString();
					if (misc::starts_with(submod.refs, '(') && misc::ends_with(submod.refs, ')')) {
						submod.refs = submod.refs.substr(1, submod.refs.size() - 2);
					}
				}
				submod.url = submoduleURL(submod.path);
				mods.push_back(submod);
			}
		}
	}
	return mods;
}

bool Git::submodule_add(const GitCloneData &data, bool force, AbstractPtyProcess *pty)
{
	bool ok = false;

	std::string cmd = "submodule add";
	if (force) {
		cmd += " -f";
	}
	cmd += fmt(" %s %s")(quoted_text(data.url))(quoted_text(data.subdir));
	GitSessionOption opt;
	opt.errout = true;
	opt.pty = pty;
	ok = (bool)exec_git(cmd, opt);

	return ok;
}

bool Git::submodule_update(GitSubmoduleUpdateData const &data, AbstractPtyProcess *pty)
{
	QString cmd = "submodule update";
	if (data.init) {
		cmd += " --init";
	}
	if (data.recursive) {
		cmd += " --recursive";
	}
	GitSessionOption opt;
	opt.errout = true;
	opt.pty = pty;
	return (bool)exec_git(cmd.toStdString(), opt);
}

std::string Git::quoted_text(std::string const &str)
{
	return process::command::quote(str);
}

bool Git::commit_(std::string const &msg, bool amend, bool sign, AbstractPtyProcess *pty)
{
	std::string cmd = "commit";
	if (amend) {
		cmd += " --amend";
	}
	if (sign) {
		cmd += " -S";
	}

	std::string text = (std::string)misc::trimmed(msg);
	if (text.empty()) {
		text = "no message";
	}
	text = quoted_text(text);
	cmd += fmt(" -m %s")(text);

	GitSessionOption opt;
	opt.pty = pty;
	return (bool)exec_git(cmd, opt);
}

bool Git::commit(std::string const &text, bool sign, AbstractPtyProcess *pty)
{
	return commit_(text, false, sign, pty);
}

bool Git::commit_amend_m(std::string const &text, bool sign, AbstractPtyProcess *pty)
{
	return commit_(text, true, sign, pty);
}

bool Git::revert(GitHash const &id)
{
	QString cmd = "revert %1";
	cmd = cmd.arg(QString::fromStdString(id.toString()));
	return (bool)git(cmd.toStdString());
}

bool Git::push_u(bool set_upstream, const std::string &remote, const std::string &branch, bool force, AbstractPtyProcess *pty)
{
	if ((FOUND)remote.find('\"') || (FOUND)branch.find('\"')) {
		return false;
	}
	std::string cmd = "push";
	if (force) {
		cmd += " --force";
	}
	if (set_upstream && !remote.empty() && !branch.empty()) {
		cmd += fmt(" -u %s %s")(quoted_text(remote))(quoted_text(branch));
	}
	GitSessionOption opt;
	opt.pty = pty;
	return (bool)exec_git(cmd, opt);
}

bool Git::push_tags(AbstractPtyProcess *pty)
{
	QString cmd = "push --tags";
	GitSessionOption opt;
	opt.pty = pty;
	return (bool)exec_git(cmd.toStdString(), opt);
}

std::vector<GitFileStatus> Git::status_s_u_(std::string *out)
{
	if (out) {
		out->clear();
	}

	std::vector<GitFileStatus> files;
	GitSessionOption opt;
	opt.use_cache = true;
	auto result = exec_git("status -s -u --porcelain", opt);
	if (result) {
		std::string text = resultStdString(result);
		if (out) {
			*out = text;
		}
		std::vector<std::string_view> lines = misc::splitLinesV(text);
		for (std::string_view const &line : lines) {
			if (line.size() > 3) {
				GitFileStatus s((std::string)line);
				if (s.code() != GitFileStatus::Code::Unknown) {
					files.push_back(s);
				}
			}
		}
	}
	return files;
}

std::vector<GitFileStatus> Git::status_s_u(std::string *out)
{
	return status_s_u_(out);
}

GitObject::Type Git::objectType(GitHash const &id)
{
	if (GitHash::isValidID(id)) {
		auto result = git(("cat-file -t " + id.toString()));
		// return (std::string)misc::trimmed(resultStdString(result));
		QString s = resultQString(result);
		if (s == "commit") {
			return GitObject::Type::COMMIT;
		} else if (s == "tree") {
			return GitObject::Type::TREE;
		} else if (s == "blob") {
			return GitObject::Type::BLOB;
		} else if (s == "tag") {
			return GitObject::Type::TAG;
		}
		return GitObject::Type::UNKNOWN;
	}
	// return {};
	return GitObject::Type::NONE;
}

std::optional<std::vector<char>> Git::cat_file(GitHash const &id)
{
	if (GitHash::isValidID(id)) {
		auto result = git(("cat-file -p " + id.toString()));
		return toByteArray(result);
	}
	return std::nullopt;
}

std::string Git::queryEntireCommitMessage(GitHash const &id)
{
	std::string ret;
	auto file = cat_file(id);
	if (file) {
		std::string message{file->data(), file->size()};
		std::vector<std::string_view> lines = misc::splitLinesV(message);
		bool header = true;
		for (std::string_view const &line : lines) {
			if (header) {
				if (line.empty()) {
					header = false;
				}
			} else {
				if (!ret.empty()) {
					ret += '\n';
				}
				ret += (std::string)line;
			}
		}
	}
	return ret;
}

void Git::resetFile(std::string const &path)
{
	git("checkout -- " + quoted_text(path));
}

void Git::resetAllFiles()
{
	git("reset --hard HEAD");
}

void Git::rm(std::string const &path, bool rm_real_file)
{
	git("rm -- " + quoted_text(path));

	if (rm_real_file) {
		session_->remove(path);
	}
}

std::string Git::rev_parse_show_toplevel()
{
	auto ret = git("rev-parse --show-toplevel");
	return (std::string)misc::trimmed(resultStdString(ret));
}

void Git::add_A()
{
	git("add -A");
}

void Git::stage(std::string const &path)
{
	git("add -- " + quoted_text(path));
}

bool Git::stage(const std::vector<std::string> &paths, AbstractPtyProcess *pty)
{
	if (paths.empty()) return false;

	std::string cmd = "add --";
	for (std::string const &path : paths) {
		cmd += ' ';
		cmd += quoted_text(path);
	}

	GitSessionOption opt;
	opt.pty = pty;
	return (bool)exec_git(cmd, opt);
}

void Git::unstage(std::string const &path)
{
	std::string cmd = "reset HEAD -- %s";
	cmd = fmt(cmd)(quoted_text(path));
	git(cmd);
}

void Git::unstage(const std::vector<std::string> &paths)
{
	if (paths.empty()) return;
	std::string cmd = "reset HEAD --";
	for (std::string const &path : paths) {
		cmd += " " + quoted_text(path);
	}
	git(cmd);
}

bool Git::unstage_all()
{
	return (bool)git("reset HEAD");
}

bool Git::pull(AbstractPtyProcess *pty)
{
	GitSessionOption opt;
	opt.pty = pty;
	return (bool)exec_git("pull", opt);
}

bool Git::fetch(AbstractPtyProcess *pty, bool prune)
{
	std::string cmd = "fetch --tags -f -j%d";
	cmd = fmt(cmd)(std::thread::hardware_concurrency());
	if (prune) {
		cmd += " --prune";
	}
	GitSessionOption opt;
	opt.pty = pty;
	return (bool)exec_git(cmd, opt);
}

bool Git::isUncommitted(const GitCommitItem &item)
{
	return !item.commit_id.isValid();
}

std::vector<std::string> Git::make_branch_list_(std::optional<GitResult> const &result)
{
	std::vector<std::string> list;
	std::vector<std::string> l = (misc::strlist)misc::splitLinesV(resultStdString(result));
	for (std::string const &s : l) {
		if (misc::starts_with(s, "* ")) list.push_back(s.substr(2));
		if (misc::starts_with(s, "  ")) list.push_back(s.substr(2));
	}
	return list;
}

void Git::createBranch(std::string const &name)
{
	git("branch " + quoted_text(name));
}

void Git::checkoutBranch(std::string const &name)
{
	git("checkout " + quoted_text(name));
}

void Git::cherrypick(std::string const &name)
{
	git("cherry-pick " + quoted_text(name));
}

std::string Git::getCherryPicking() const
{
	QString dir = QString::fromStdString(workingDir());
	QString path = dir / ".git/CHERRY_PICK_HEAD";
	QFile file(path);
	if (file.open(QFile::ReadOnly)) {
		QByteArray ba = file.readLine();
		std::string line{misc::trimmed(QBA(ba).sv())};
		if (GitHash::isValidID(line)) {
			return line;
		}
	}
	return {};
}

std::string Git::getMessage(std::string const &id)
{
	auto result = git("show --no-patch --pretty=%s " + id);
	return (std::string)misc::trimmed(resultStdString(result));
}

void Git::mergeBranch(std::string const &name, GitMergeFastForward ff, bool squash)
{
	std::string cmd = "merge ";
	switch (ff) {
	case GitMergeFastForward::No:
		cmd += "--no-ff ";
		break;
	case GitMergeFastForward::Only:
		cmd += "--ff-only ";
		break;
	default:
		cmd += "--ff ";
		break;
	}
	if (squash) {
		cmd += "--squash ";
	}
	git(cmd + quoted_text(name));
}

bool Git::deleteBranch(const std::string &name)
{
	return (bool)git("branch -D " + quoted_text(name));
}

bool Git::checkout(std::string const &branch_name, std::string const &id) // oops! `switch` is C's keyword
{
	// use `switch` instead of `checkout`
	std::string cmd;
	if (id.empty()) {
		cmd = fmt("switch %s")(quoted_text(branch_name));
	} else {
		cmd = fmt("switch -c %s %s")(quoted_text(branch_name))(id);
	}
	return (bool)git(cmd);
}

bool Git::checkout_detach(std::string const &id)
{
	return (bool)git("checkout --detach " + id);
}

void Git::rebaseBranch(std::string const &name)
{
	git("rebase " + quoted_text(name));
}

bool Git::rebase_continue()
{
	return (bool)git("rebase --continue");
}

bool Git::rebase_quit()
{
	return (bool)git("rebase --quit");
}

bool Git::rebase_abort()
{
	return (bool)git("rebase --abort");
}

std::vector<std::string> Git::getRemotes()
{
	std::vector<std::string> ret;
	auto result = git("remote");
	std::vector<std::string> lines = (misc::strlist)misc::splitLinesV(resultStdString(result));
	for (std::string const &line: lines) {
		if (!line.empty()) {
			ret.push_back(line);
		}
	}
	return ret;
}

GitUser Git::getUser(GitSource purpose)
{
	PROFILE;
	GitUser user;
	bool global = purpose == GitSource::Global;
	bool local = purpose == GitSource::Local;
	std::string arg1;
	if (global) arg1 = "--global";
	if (local) arg1 = "--local";
	GitSessionOption opt;
	opt.use_cache = true;
	opt.chdir = !global;
	{
#if 1
		auto user_name = std::async(std::launch::async, [&](){
			return exec_git(fmt("config %s user.name")(arg1), opt);
		});
		auto user_email = std::async(std::launch::async, [&](){
			return exec_git(fmt("config %s user.email")(arg1), opt);
		});
		user.name = misc::trimmed(resultStdString(user_name.get()));
		user.email = misc::trimmed(resultStdString(user_email.get()));
#else
		auto user_name = exec_git(fmt("config %s user.name")(arg1), opt);
		auto user_email = exec_git(fmt("config %s user.email")(arg1), opt);
		user.name = misc::trimmed(resultStdString(user_name));
		user.email = misc::trimmed(resultStdString(user_email));
#endif
	}
	return user;
}

void Git::setUser(const GitUser &user, bool global)
{
	bool unset = !user;
	std::string config = global ? "--global" : "--local";
	if (unset) {
		config += " --unset";
	}
	GitSessionOption opt;
	opt.chdir = !global;
	exec_git(fmt("config %s user.name %s")(config)(quoted_text(user.name)), opt);
	exec_git(fmt("config %s user.email %s")(config)(quoted_text(user.email)), opt);
}

bool Git::reset_head1()
{
	return (bool)git("reset HEAD~1");
}

bool Git::reset_hard()
{
	return (bool)git("reset --hard");
}

bool Git::clean_df()
{
	return (bool)git("clean -df");
}

bool Git::stash()
{
	return (bool)git("stash");
}

bool Git::stash_apply()
{
	return (bool)git("stash apply");
}

bool Git::stash_drop()
{
	return (bool)git("stash drop");
}

bool Git::rm_cached(std::string const &file)
{
	std::string cmd = fmt("rm --cached -- %s")(quoted_text(file));
	return (bool)git(cmd);
}

std::vector<GitRemote> Git::remote_v()
{
	std::vector<GitRemote> ret;
	auto result = git("remote -v");
	std::vector<std::string> lines = (misc::strlist)misc::splitLinesV(resultStdString(result));
	for (std::string const &line : lines) {
		auto i = line.find('\t');
		auto j = line.find(" (");
		if ((FOUND)i && (FOUND)j && i > 0 && i < j) {
			GitRemote r;
			r.name = line.substr(0, i);
			r.ssh_key = gitinfo().ssh_key_override;
			std::string url = line.substr(i + 1, j - i - 1);
			std::string type = line.substr(j + 1);
			if (misc::starts_with(type, '(') && misc::ends_with(type, ')')) {
				type = type.substr(1, type.size() - 2);
				if (type == "fetch") {
					r.url_fetch = url;
				} else if (type == "push") {
					r.url_push = url;
				}
			}
			ret.push_back(r);
		}
	}
	std::sort(ret.begin(), ret.end(), [](GitRemote const &a, GitRemote const &b){
		return a.name < b.name;
	});
	size_t i = ret.size();
	if (i > 1) {
		i--;
		while (i > 0) {
			i--;
			if ((ret)[i].name == (ret)[i + 1].name) {
				if ((ret)[i].url_fetch.empty()) {
					(ret)[i].url_fetch = (ret)[i + 1].url_fetch;
				}
				if ((ret)[i].url_push.empty()) {
					(ret)[i].url_push = (ret)[i + 1].url_push;
				}
				ret.erase(ret.begin() + i + 1);
			}
		}
	}
	return ret;
}

void Git::setRemoteURL(GitRemote const &remote)
{
	std::string cmd = fmt("remote set-url %s %s")
			(quoted_text(remote.name))
			(quoted_text(remote.url_fetch));
	git(cmd);
}

void Git::addRemoteURL(GitRemote const &remote)
{
	std::string cmd = fmt("remote add %s %s")
			(quoted_text(remote.name))
			(quoted_text(remote.url_fetch));
	gitinfo().ssh_key_override = remote.ssh_key;
	git(cmd);
}

void Git::removeRemote(std::string const &name)
{
	std::string cmd = "remote remove ";
	cmd += quoted_text(name);
	git(cmd);
}

std::optional<Git::ReflogItemList> Git::reflog(int maxcount)
{
	ReflogItemList ret;
	std::string cmd = fmt("reflog --no-abbrev --raw -n %d")(maxcount);
	auto result = git(cmd);
	if (!result) return std::nullopt;
	std::vector<char> ba = toByteArray(result);
	if (!ba.empty()) {
		GitReflogItem item;
		char const *begin = ba.data();
		char const *end = begin + ba.size();
		char const *left = begin;
		char const *ptr = begin;
		while (1) {
			int c = 0;
			if (ptr < end) {
				c = *ptr;
			}
			if (c == '\r' || c == '\n' || c == 0) {
				int d = 0;
				std::string line{left, size_t(ptr - left)};
				if (left < ptr) {
					d = *left & 0xff;
				}
				if (d == ':') {
					// ex. ":100644 100644 bb603836fb597cca994309a1f0a52251d6b20314 d6b9798854debee375bb419f0f2ed9c8437f1932 M\tsrc/MainWindow.cpp"
					auto tab = line.find('\t');
					if ((FOUND)tab && tab > 1) {
						std::string tmp = line.substr(1, tab - 1);
						std::string path = line.substr(tab + 1);
						std::vector<std::string_view> cols = misc::splitWords(tmp);
						if (!path.empty() && cols.size() == 5) {
							GitReflogItem::File file;
							file.atts_a = cols[0];
							file.atts_b = cols[1];
							file.id_a = cols[2];
							file.id_b = cols[3];
							file.type = cols[4];
							file.path = path;
							item.files.push_back(file);
						}
					}
				} else {
					bool start = isxdigit(d);
					if (start || c == 0) {
						if (!item.id.empty()) {
							ret.push_back(item);
						}
					}
					if (start) {
						// ex. "0a2a8b6b66f48bcbf985d8a2afcd14ff41676c16 HEAD@{188}: commit: message"
						item = GitReflogItem();
						auto i = line.find(": ");
						if ((FOUND)i && i > 0) {
							auto j = line.find(": ", i + 2);
							if ((FOUND)j && j > 2) {
								item.head = line.substr(0, i);
								item.command = line.substr(i + 2, j - i - 2);
								item.message = line.substr(j + 2);
								if (item.head.size() > GIT_ID_LENGTH) {
									item.id = item.head.substr(0, GIT_ID_LENGTH);
									item.head = item.head.substr(GIT_ID_LENGTH + 1);
								}
							}
						}
					}
				}
				if (c == 0) break;
				ptr++;
				left = ptr;
			} else {
				ptr++;
			}
		}
	}
	return ret;
}

// Git::FileStatus



GitFileStatus::Code GitFileStatus::parseFileStatusCode(char x, char y)
{
	if (x == ' ' && y == 'A') return GitFileStatus::Code::AddedToIndex;
	if (x == ' ' && (y == 'M' || y == 'D')) return GitFileStatus::Code::NotUpdated;
	if (x == 'M' && (y == 'M' || y == 'D' || y == ' ')) return GitFileStatus::Code::UpdatedInIndex;
	if (x == 'A' && (y == 'M' || y == 'D' || y == ' ')) return GitFileStatus::Code::AddedToIndex;
	if (x == 'D' && (y == 'M' || y == ' ')) return GitFileStatus::Code::DeletedFromIndex;
	if (x == 'R' && (y == 'M' || y == 'D' || y == ' ')) return GitFileStatus::Code::RenamedInIndex;
	if (x == 'C' && (y == 'M' || y == 'D' || y == ' ')) return GitFileStatus::Code::CopiedInIndex;
	if (x == 'C' && (y == 'M' || y == 'D' || y == ' ')) return GitFileStatus::Code::CopiedInIndex;
	if (x == 'D' && y == 'D') return GitFileStatus::Code::Unmerged_BothDeleted;
	if (x == 'A' && y == 'U') return GitFileStatus::Code::Unmerged_AddedByUs;
	if (x == 'U' && y == 'D') return GitFileStatus::Code::Unmerged_DeletedByThem;
	if (x == 'U' && y == 'A') return GitFileStatus::Code::Unmerged_AddedByThem;
	if (x == 'D' && y == 'U') return GitFileStatus::Code::Unmerged_DeletedByUs;
	if (x == 'A' && y == 'A') return GitFileStatus::Code::Unmerged_BothAdded;
	if (x == 'U' && y == 'U') return GitFileStatus::Code::Unmerged_BothModified;
	if (x == '?' && y == '?') return GitFileStatus::Code::Untracked;
	if (x == '!' && y == '!') return GitFileStatus::Code::Ignored;
	return GitFileStatus::Code::Unknown;
}

void GitFileStatus::parse(std::string const &text)
{
	data = Data();
	if (text.size() > 3) {
		char const *p = text.c_str();
		if (p[2] == ' ') {
			data.code_x = p[0];
			data.code_y = p[1];

			size_t i = std::string::npos;
			if (p[0] == 'R' || p[0] == 'C' || p[1] == 'R' || p[1] == 'C') {
				bool quoted = false;
				for (size_t pos = 3; pos < text.size(); ++pos) {
					if (quoted && text[pos] == '\\') { ++pos; continue; }
					if (text[pos] == '"') quoted = !quoted;
					if (!quoted && text.compare(pos, 4, " -> ") == 0) { i = pos; break; }
				}
			}
			if ((FOUND)i && i > 3) {
				data.rawpath1 = text.substr(3, i - 3);
				data.rawpath2 = text.substr(i + 4);
				data.path1 = gitTrimPath(data.rawpath1);
				data.path2 = gitTrimPath(data.rawpath2);
			} else {
				data.rawpath1 = text.substr(3);
				data.path1 = gitTrimPath(data.rawpath1);
				data.path2 = {};
			}

			data.code = parseFileStatusCode(data.code_x, data.code_y);
		}
	}
}

std::vector<char> Git::blame(std::string const &path)
{
	std::string cmd = "blame --porcelain --abbrev=40 %s";
	cmd = fmt(cmd)(quoted_text(path));
	auto result = git(cmd);
	if (result) {
		return toByteArray(result);
	}
	return {};
}

std::vector<Git::RemoteInfo> Git::ls_remote()
{
	std::vector<RemoteInfo> list;
	std::string cmd = "ls-remote";
	auto result = git(cmd);
	if (result) {
		std::vector<std::string> lines = (misc::strlist)misc::splitLinesV(resultStdString(result));
		for (std::string const &line : lines) {
			std::vector<std::string_view> words = misc::splitWords(line);
			RemoteInfo info;
			info.commit_id = std::string{words[0]};
			if (words.size() == 2 && GitHash::isValidID(info.commit_id)) {
				info.name = std::string{words[1]};
				list.push_back(info);
			}
		}
	}
	return list;
}

std::string Git::signingKey(GitSource purpose)
{
	std::string arg1;
	if (purpose == GitSource::Global) arg1 = "--global";
	if (purpose == GitSource::Local) arg1 = "--local";
	std::string cmd = "config %s user.signingkey";
	cmd = fmt(cmd)(arg1);
	GitSessionOption opt;
	opt.chdir = purpose != GitSource::Global;
	auto result = exec_git(cmd, opt);
	if (result) {
		return (std::string)misc::trimmed(resultStdString(result));
	}
	return {};
}

bool Git::setSigningKey(std::string const &id, bool global)
{
	for (auto i : id) {
		if (!QChar(i).isLetterOrNumber()) return false;
	}

	std::string cmd = "config %s %s user.signingkey %s";
	cmd = fmt(cmd)(global ? "--global" : "--local")(id.empty() ? "--unset" : "")(quoted_text(id));
	GitSessionOption opt;
	opt.chdir = !global;
	return (bool)exec_git(cmd, opt);
}

GitSignPolicy Git::signPolicy(GitSource source)
{
	std::string arg1;
	if (source == GitSource::Global) arg1 = "--global";
	if (source == GitSource::Local)  arg1 = "--local";
	std::string cmd = fmt("config %s commit.gpgsign")(arg1);
	GitSessionOption opt;
	opt.chdir = source != GitSource::Global;
	auto result = exec_git(cmd, opt);
	if (result) {
		std::string t{misc::trimmed(resultStdString(result))};
		if (t == "false") return GitSignPolicy::False;
		if (t == "true")  return GitSignPolicy::True;
	}
	return GitSignPolicy::Unset;
}

bool Git::setSignPolicy(GitSource source, GitSignPolicy policy)
{
	std::string arg1;
	if (source == GitSource::Global) arg1 = "--global";
	if (source == GitSource::Local)  arg1 = "--local";
	std::string arg2;
	std::string arg3;
	if (policy == GitSignPolicy::False) {
		arg3 = "false";
	} else if (policy == GitSignPolicy::True) {
		arg3 = "true";
	} else {
		arg2 = "--unset";
	}
	std::string cmd = fmt("config %s %s commit.gpgsign %s")(arg1)(arg2)(arg3);
	GitSessionOption opt;
	opt.chdir = source != GitSource::Global;
	return (bool)exec_git(cmd, opt);
}

bool Git::configGpgProgram(std::string const &path, bool global)
{
	std::string cmd = "config ";
	if (global) {
		cmd += "--global ";
	}
	if (path.empty()) {
		cmd += "--unset ";
	}
	cmd += "gpg.program ";
	if (!path.empty()) {
		cmd += quoted_text(path);
	}
	return (bool)git_nochdir(cmd, nullptr);
}

//

std::vector<GitSubmoduleItem> parseGitSubModules(const QByteArray &ba)
{
	std::vector<GitSubmoduleItem> ret;
	
	std::vector<std::string> lines = (misc::strlist)misc::splitLinesV({ba.data(), (size_t)ba.size()});
	GitSubmoduleItem submod;
	auto Push = [&](){
		if (!submod.name.empty()) {
			ret.push_back(submod);
		}
		submod = {};
	};
	for (size_t i = 0; i < lines.size(); i++) {
		std::string_view line = misc::trimmed(lines[i]);
		if (misc::starts_with(line, '[')) {
			Push();
			if (misc::starts_with(line, "[submodule ") && misc::ends_with(line, ']')) {
				size_t i = 11;
				size_t j = line.size() - 1;
				if (i + 1 < j && line[i] == '\"') {
					if (line[j - 1] == '\"') {
						i++;
						j--;
					}
				}
				submod.name = line.substr(i, j - i);
			}
		} else {
			auto i = line.find('=');
			if ((FOUND)i && i > 0) {
				std::string key{misc::trimmed(line.substr(0, i))};
				std::string val{misc::trimmed(line.substr(i + 1))};
				if (key == "path") {
					submod.path = val;
				} else if (key == "url") {
					submod.url = val;
				}
			}
		}
	}
	Push();
	
	return ret;	
}

std::shared_ptr<AbstractGitSession> GitContext::connect() const
{
#if 1
	GitBasicSession::Commands cmds;
	cmds.git_command = git_command;
	cmds.ssh_command = ssh_command;
	return std::make_shared<GitBasicSession>(cmds);
#else
#ifdef UNSAFE_ENABLED
	auto ret = std::make_shared<GitRemoteSshSession>();
	std::shared_ptr<SshConnection> ssh = std::make_shared<SshConnection>();
	std::string host = "192.168.0.80";
	int port = 22;
	bool passwd = false;
	std::string uid;
	std::string pwd;
	ssh->connect(host, port, passwd, uid, pwd);
	ret->connect(ssh, "/usr/bin/git");
	return ret;
#endif
#endif
}

// Read bounded batches through one Git process. Commit bodies are length-framed,
// so embedded newlines, delimiters and encodings retain parseCommit semantics.
std::optional<GitCommitItemList> Git::readCommits(std::vector<GitHash> const &ids)
{
	if (ids.empty()) return GitCommitItemList();
	for (auto const &id : ids) {
		if (!id.isValid()) return {};
	}
	QProcess process;
	process.setWorkingDirectory(QString::fromStdString(workingDir()));
	process.setStandardErrorFile(QProcess::nullDevice());
	process.start(QString::fromStdString(gitinfo().git_command), {"--no-pager", "cat-file", "--batch"});
	if (!process.waitForStarted(10000)) return {};
	struct StopProcess {
		QProcess &process;
		~StopProcess() {
			if (process.state() != QProcess::NotRunning) {
				process.kill(); process.waitForFinished(1000);
			}
		}
	} stop_process{process};
	QElapsedTimer deadline;
	deadline.start();
	QByteArray buffer;
	auto Receive = [&]() {
		if (deadline.elapsed() >= 120000) return false;
		if (!process.bytesAvailable() && !process.waitForReadyRead(30000)) return false;
		buffer += process.readAllStandardOutput();
		return buffer.size() <= 32 * 1024 * 1024;
	};
	std::vector<GitCommitItem> result;
	result.reserve(ids.size());
	for (size_t start = 0; start < ids.size(); start += 64) {
		if (deadline.elapsed() >= 120000) return {};
		auto end = std::min(ids.size(), start + 64);
		QByteArray request;
		for (size_t i = start; i < end; ++i) request += QByteArray::fromStdString(ids[i].toString()) + '\n';
		if (process.write(request) != request.size()) return {};
		for (size_t i = start; i < end; ++i) {
			qsizetype newline;
			while ((newline = buffer.indexOf('\n')) < 0) {
				if (buffer.size() > 128 || !Receive()) return {};
			}
			if (newline > 128) return {};
			auto header = buffer.left(newline).split(' ');
			if (header.size() != 3 || header[0] != QByteArray::fromStdString(ids[i].toString()) || header[1] != "commit") return {};
			bool ok = false;
			auto size = header[2].toLongLong(&ok);
			if (!ok || size < 0 || size > 16 * 1024 * 1024) return {};
			buffer.remove(0, newline + 1);
			while (buffer.size() < size + 1) {
				if (!Receive()) return {};
			}
			if (buffer.at(size) != '\n') return {};
			auto content = buffer.left(size);
			auto item = parseCommit(QBA(content).vc());
			if (!item) return {};
			item->commit_id = ids[i];
			result.push_back(std::move(*item));
			buffer.remove(0, size + 1);
		}
	}
	process.closeWriteChannel();
	if (process.state() != QProcess::NotRunning && !process.waitForFinished(10000)) return {};
	if (process.exitStatus() != QProcess::NormalExit || process.exitCode() != 0 ||
		!buffer.isEmpty() || !process.readAllStandardOutput().isEmpty()) return {};
	return GitCommitItemList(std::move(result));
}

// Include all roots (not just HEAD), symbolic HEAD and shallow/graft boundaries.
// An unavailable snapshot means "refresh", never "unchanged".
std::optional<std::string> Git::historyState()
{
	std::string state;
	auto refs = git_nolog("for-each-ref --format=\"%(HEAD) %(refname) %(objectname) %(symref) %(upstream)\"", nullptr);
	if (!refs || refs->exit_code() != 0) return {};
	state = resultStdString(refs);
	// %(HEAD) identifies the attached branch; --verify also covers detached HEAD.
	auto paths = git_nolog("rev-parse --git-path shallow --git-path info/grafts --verify HEAD", nullptr);
	if (!paths || paths->exit_code() != 0) return {};
	auto lines = QString::fromStdString(resultStdString(paths)).split('\n', Qt::SkipEmptyParts);
	if (lines.size() != 3 || !GitHash::isValidID(lines.last().toStdString())) return {};
	state += lines.takeLast().toStdString() + "\n";
	for (auto const &line : lines) {
		auto path = QFileInfo(line).isAbsolute() ? line : QString::fromStdString(workingDir()) + '/' + line;
		QFile file(path);
		if (!file.exists()) { state += "missing:"; continue; }
		if (!file.open(QIODevice::ReadOnly) || file.size() > 1024 * 1024) return {};
		auto bytes = file.readAll();
		if (file.error() != QFile::NoError) return {};
		state += std::to_string(bytes.size()) + ":" + bytes.toStdString();
	}
	return state;
}
