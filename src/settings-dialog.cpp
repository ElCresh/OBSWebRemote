#include "settings-dialog.hpp"

#include <obs-module.h>

#include <QCheckBox>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QLineEdit>
#include <QPushButton>
#include <QRandomGenerator>
#include <QSpinBox>
#include <QVBoxLayout>

WebRemoteSettingsDialog::WebRemoteSettingsDialog(int curPort, const QString &curToken,
						 bool curWatchdogEnabled,
						 int curWatchdogInterval,
						 const QString &curWebPassword,
						 QWidget *parent)
	: QDialog(parent)
{
	setWindowTitle(obs_module_text("WebRemote.Title"));
	setModal(true);

	m_port = new QSpinBox(this);
	m_port->setRange(1, 65535);
	m_port->setValue(curPort);

	m_token = new QLineEdit(this);
	m_token->setText(curToken);
	m_token->setMinimumWidth(280);

	auto *genBtn = new QPushButton(obs_module_text("WebRemote.GenerateToken"), this);

	auto *tokenRow = new QHBoxLayout;
	tokenRow->addWidget(m_token, 1);
	tokenRow->addWidget(genBtn);

	m_wdEnabled = new QCheckBox(this);
	m_wdEnabled->setChecked(curWatchdogEnabled);

	m_wdInterval = new QSpinBox(this);
	m_wdInterval->setRange(1, 300);
	m_wdInterval->setSuffix(" s");
	m_wdInterval->setValue(curWatchdogInterval > 0 ? curWatchdogInterval : 5);

	m_webPassword = new QLineEdit(this);
	m_webPassword->setText(curWebPassword);
	m_webPassword->setEchoMode(QLineEdit::Password);
	m_webPassword->setMinimumWidth(280);

	auto *form = new QFormLayout;
	form->addRow(obs_module_text("WebRemote.Port"), m_port);
	form->addRow(obs_module_text("WebRemote.Token"), tokenRow);
	form->addRow(obs_module_text("WebRemote.WatchdogEnabled"), m_wdEnabled);
	form->addRow(obs_module_text("WebRemote.WatchdogInterval"), m_wdInterval);
	form->addRow(obs_module_text("WebRemote.WebUiPassword"), m_webPassword);

	auto *bb = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);

	auto *root = new QVBoxLayout(this);
	root->addLayout(form);
	root->addWidget(bb);

	connect(genBtn, &QPushButton::clicked, this, &WebRemoteSettingsDialog::onGenerateToken);
	connect(bb, &QDialogButtonBox::accepted, this, &QDialog::accept);
	connect(bb, &QDialogButtonBox::rejected, this, &QDialog::reject);
}

int WebRemoteSettingsDialog::port() const
{
	return m_port->value();
}

QString WebRemoteSettingsDialog::token() const
{
	return m_token->text().trimmed();
}

bool WebRemoteSettingsDialog::watchdogEnabled() const
{
	return m_wdEnabled->isChecked();
}

int WebRemoteSettingsDialog::watchdogInterval() const
{
	return m_wdInterval->value();
}

QString WebRemoteSettingsDialog::webPassword() const
{
	return m_webPassword->text();
}

void WebRemoteSettingsDialog::onGenerateToken()
{
	static const char hex[] = "0123456789abcdef";
	auto *gen = QRandomGenerator::global();
	QString s;
	s.reserve(32);
	for (int i = 0; i < 32; ++i)
		s.append(QChar::fromLatin1(hex[gen->bounded(16)]));
	m_token->setText(s);
}
