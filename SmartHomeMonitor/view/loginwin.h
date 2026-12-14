#ifndef LOGINWIN_H
#define LOGINWIN_H

#include <QWidget>
#include "model/usermodel.h"

namespace Ui { class LoginWin; }
class FaceLoginPanel;
class FaceEnrollPanel;
class MsgBox;
class QLineEdit;
class QLabel;

class LoginWin : public QWidget
{
    Q_OBJECT
public:
    explicit LoginWin(QWidget* parent = nullptr);
    ~LoginWin() override;

signals:
    // 登录成功，带用户信息
    void loginSuccess(const UserInfo& user);

protected:
    void resizeEvent(QResizeEvent* event) override;

private slots:
    void onLogin();
    void onFaceLogin();     // 打开人脸登录面板
    void onFaceEnroll();    // 打开人脸采集面板
    void onRegister();      // 打开注册面板
    void doRegister();      // 提交注册

private:
    void showPasswordPanel();
    void showPanel(QWidget* panel);
    void onMsgConfirmed();          // 提示弹窗点"确定"后的跳转
    void buildRegisterPanel();      // 代码构建注册面板（linuxfb 下不能用独立窗口）

    enum PendingMode { PendingNone, PendingLogin, PendingEnroll };

    Ui::LoginWin* ui;
    FaceLoginPanel*  m_faceLogin;
    FaceEnrollPanel* m_faceEnroll;
    MsgBox*          m_msgBox;

    // 注册面板（本窗口子控件，覆盖显示）
    QWidget*   m_registerPanel = nullptr;
    QLineEdit* m_regAccount = nullptr;
    QLineEdit* m_regPwd     = nullptr;
    QLineEdit* m_regPwd2    = nullptr;
    QLineEdit* m_regName    = nullptr;
    QLabel*    m_regError   = nullptr;

    PendingMode m_pendingMode;
    UserInfo    m_pendingUser;
};

#endif // LOGINWIN_H