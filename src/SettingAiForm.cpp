#include "SettingAiForm.h"
#include "ui_SettingAiForm.h"
#include "ApplicationGlobal.h"
#include "Logger.h"
#include "SelectAiModelDialog.h"
#include <ChangePinDialog.h>
#include <QMessageBox>
#include <SecureStoreGUI.h>
#include <ai/GenerativeAI.h>
#include <common/q/helper.h>

/**
 * @brief コンストラクタ。UIを初期化し、プロバイダ一覧とAIモデルプリセット一覧をコンボボックスに追加する。
 * @param parent 親ウィジェット
 */
SettingAiForm::SettingAiForm(QWidget *parent)
	: AbstractSettingForm(parent)
	, ui(new Ui::SettingAiForm)
{
	ui->setupUi(this);
	ui->spinBox_timeout->setRange(1, GenerativeAI::max_timeout_seconds);

}

/**
 * @brief デストラクタ。
 */
SettingAiForm::~SettingAiForm()
{
	delete ui;
}

/**
 * @brief 設定ファイルとフォームバッファの間でデータを同期する。
 * @param save true のとき: フォームバッファ → 設定ファイル (OK ボタン押下時)
 *             false のとき: 設定ファイル → フォームバッファ (設定画面を開いたとき)
 */
void SettingAiForm::exchange(bool save)
{
	ApplicationSettings *s = settings();

	if (save) { // UI -> 設定ファイル
		
		s->ai_timeout_seconds = ui->spinBox_timeout->value();
		s->generate_commit_message_with_ai = ui->groupBox_generate_commit_message_by_ai->isChecked();
		
		if (ui->radioButton_kek_store_local_file->isChecked()) {
			global->vault_backend_kind = localvault::BackendKind::File;
		} else if (ui->radioButton_kek_store_system_secure_storage->isChecked()) {
			global->vault_backend_kind = localvault::BackendKind::System;
		}
		
		localvault::setEmptyPinAllowed(ui->checkBox_allow_empty_pin->isChecked());
		
	} else { // 設定ファイル -> UI

		ui->spinBox_timeout->setValue(s->ai_timeout_seconds);
		ui->groupBox_generate_commit_message_by_ai->setChecked(s->generate_commit_message_with_ai);
		
		if (global->vault_backend_kind == localvault::BackendKind::File) {
			ui->radioButton_kek_store_local_file->setChecked(true);
		} else if (global->vault_backend_kind == localvault::BackendKind::System) {
			ui->radioButton_kek_store_system_secure_storage->setChecked(true);
		}
		
		ui->checkBox_allow_empty_pin->setChecked(localvault::isEmptyPinAllowed());
		
	}
}

/**
 * @brief AIによるコミットメッセージ生成のグループボックスがクリックされたとき。
 *        有効化しようとした場合、クラウドへのデータ送信を警告するダイアログを表示する。
 *        ユーザーがキャンセルすると有効化を取り消す。
 */
void SettingAiForm::on_groupBox_generate_commit_message_by_ai_clicked(bool checked)
{
	if (checked) {
		QString msg = tr("ATTENTION");
		msg += "\n\n";
		// ja: AIを利用したコミットメッセージの生成機能を有効にすると、ローカルコンテンツの一部がクラウドサービスに送信されることに同意したものと見なされます。
		msg += tr("By enabling the commit message generation feature using AI, you are deemed to agree that part of your local content will be sent to the cloud service.");
		msg += "\n\n";
		// ja: あなたはAIモデルの選択、APIの利用料金、情報セキュリティに注意する必要があります。
		msg += tr("You should be aware of AI model selection, API usage fees, and information security.");
		if (QMessageBox::warning(this, tr("Commit Message Generation with AI"), msg, QMessageBox::Ok, QMessageBox::Cancel) != QMessageBox::Ok)	{
			ui->groupBox_generate_commit_message_by_ai->setChecked(false);
		}
	}
}

void SettingAiForm::on_pushButton_model_config_clicked()
{
	SelectAiModelDialog dlg(this, ui->spinBox_timeout->value());
	dlg.exec(this);
}

void SettingAiForm::lockVault()
{
	if (global->vault_) {
		if (global->vault_->vault) {
			global->vault_->vault->lock();
		}
		global->resetVault();
	}
}

void SettingAiForm::on_pushButton_change_pin_clicked()
{
	lockVault();
	
	ChangePinDialog dlg(this, global->vault_schema(), global->vault_.get());
	dlg.exec();
}

void SettingAiForm::on_pushButton_lock_vault_clicked()
{
	lockVault();
}

void SettingAiForm::on_pushButton_destroy_vault_clicked()
{
	{
#if 0
	auto r = QMessageBox::question(this, tr("Destroy Vault"), tr("Are you sure you want to destroy the Vault? This action cannot be undone."), QMessageBox::Yes | QMessageBox::No);
	if (r != QMessageBox::Yes) {
		return;
	}
#else
		QMessageBox mb(QMessageBox::Question, tr("Destroy Vault"), tr("Are you sure you want to destroy the Vault? This action cannot be undone."), QMessageBox::Yes | QMessageBox::No, this);
		mb.setDefaultButton(QMessageBox::No);
		if (mb.exec() != QMessageBox::Yes) {
			goto done;
		}
#endif
		
		lockVault();
		auto *vault = global->unlockVault(this, false);
		if (vault) {
			global->destroyVault();
		} else {
			QMessageBox::warning(this, tr("Destroy Vault"), tr("Failed to unlock the Vault."));
		}
	}
done:;	
	ui->pushButton_destroy_vault->setEnabled(false);
	ui->checkBox_confirm_destroy_vault->setChecked(false);
}

void SettingAiForm::on_checkBox_confirm_destroy_vault_checkStateChanged(const Qt::CheckState &arg1)
{
	ui->pushButton_destroy_vault->setEnabled(arg1 == Qt::Checked);
}

void SettingAiForm::on_radioButton_kek_store_local_file_clicked()
{
	global->vault_backend_kind = localvault::BackendKind::File;
}


void SettingAiForm::on_radioButton_kek_store_system_secure_storage_clicked()
{
	global->vault_backend_kind = localvault::BackendKind::System;
}


void SettingAiForm::on_checkBox_allow_empty_pin_checkStateChanged(const Qt::CheckState &arg1)
{
	localvault::setEmptyPinAllowed(arg1 == Qt::Checked);
}

