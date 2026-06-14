#pragma once

#include <QDialog>
#include <QString>

class QSpinBox;
class QLineEdit;
class QCheckBox;

class WebRemoteSettingsDialog : public QDialog {
	Q_OBJECT

public:
	WebRemoteSettingsDialog(int curPort, const QString &curToken,
				bool curWatchdogEnabled, int curWatchdogInterval,
				const QString &curWebPassword, QWidget *parent);

	int     port()  const;
	QString token() const;
	bool    watchdogEnabled()  const;
	int     watchdogInterval() const;
	QString webPassword() const;

private slots:
	void onGenerateToken();

private:
	QSpinBox  *m_port;
	QLineEdit *m_token;
	QCheckBox *m_wdEnabled;
	QSpinBox  *m_wdInterval;
	QLineEdit *m_webPassword;
};
