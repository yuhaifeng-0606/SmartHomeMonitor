#include "loginwin.h"
#include "ui_loginwin.h"
#include "core/md5util.h"
#include "core/iconprovider.h"
#include "core/facelogin.h"
#include "view/facepanel.h"
#include "view/screenfit.h"
#include "view/softkeyboard.h"
#include "view/msgbox.h"

#include "core/datasource.h"
#include "net/remoteclient.h"
#include "core/syncserver.h"

#include <QResizeEvent>
#include <QLineEdit>
#include <QLabel>
#include <QPushButton>
#include <QVBoxLayout>
#include <QHBoxLayout>

LoginWin::LoginWin(QWidget* parent)
    : QWidget(parent), ui(new Ui::LoginWin),
      m_faceLogin(nullptr), m_faceEnroll(nullptr), m_msgBox(nullptr),
      m_pendingMode(PendingNone)
{
    ui->setupUi(this);
    // 账号/密码输入框前置图标
    ui->accountEdit->addAction(IconProvider::icon("person"), QLineEdit::LeadingPosition);
    ui->passwordEdit->addAction(IconProvider::icon("lock"), QLineEdit::LeadingPosition);
    connect(ui->btnLogin, &QPushButton::clicked, this, &LoginWin::onLogin);
    connect(ui->passwordEdit, &QLineEdit::returnPressed, this, &LoginWin::onLogin);
    connect(ui->btnFaceLogin, &QPushButton::clicked, this, &LoginWin::onFaceLogin);
    connect(ui->btnFaceEnroll, &QPushButton::clicked, this, &LoginWin::onFaceEnroll);

    // 小屏输入框给最小高度，否则被布局压扁、文字被垂直裁切
    if (ScreenFit::isSmallScreen()) {
        ui->accountEdit->setMinimumHeight(28);
        ui->passwordEdit->setMinimumHeight(28);
        ui->btnLogin->setMinimumHeight(30);
    }

    // 嵌入式小屏：无物理键盘，点击输入框弹软键盘
    SoftKeyboard::attach(ui->accountEdit);
    SoftKeyboard::attach(ui->passwordEdit);
    // 小屏自适应 + 无系统标题栏补关闭按钮（桌面大屏不生效）
    ScreenFit::fitWindow(this);
    ScreenFit::enableCloseButton(this);

    // 进登录页时不自动弹软键盘：清掉输入框焦点（点一下才弹）
    ui->accountEdit->clearFocus();
    ui->passwordEdit->clearFocus();
    this->setFocus();

    // 人脸面板做成本窗口子控件（linuxfb 上独立顶层窗口会段错误），覆盖显示
    m_faceLogin = new FaceLoginPanel(this);
    m_faceLogin->hide();
    connect(m_faceLogin, &FaceLoginPanel::back, this, &LoginWin::showPasswordPanel);
    connect(m_faceLogin, &FaceLoginPanel::loginSuccess, this, [this](const QString& account) {
        UserModel model;
        const UserInfo user = model.findByAccount(account);
        if (!user.valid) {
            ui->errorLabel->setText(model.lastError());
            showPasswordPanel();
            return;
        }
        ui->errorLabel->clear();
        m_pendingMode = PendingLogin;
        m_pendingUser = user;
        m_msgBox->showMessage(QStringLiteral("识别成功"),
                              QStringLiteral("欢迎回来，%1").arg(user.name));
    });

    m_faceEnroll = new FaceEnrollPanel(this);
    m_faceEnroll->hide();
    connect(m_faceEnroll, &FaceEnrollPanel::back, this, &LoginWin::showPasswordPanel);
    connect(m_faceEnroll, &FaceEnrollPanel::enrolled, this, [this](const QString& account) {
        m_pendingMode = PendingEnroll;
        m_msgBox->showMessage(QStringLiteral("采集成功"),
                              QStringLiteral("已为人脸账号 %1 建立模板，返回后可人脸登录").arg(account));
    });

    // 初始按窗口尺寸摆放两个面板
    m_faceLogin->setGeometry(rect());
    m_faceEnroll->setGeometry(rect());

    // 成功提示弹窗（子控件；linuxfb 上 QMessageBox 是顶层窗口会段错误）
    m_msgBox = new MsgBox(this);
    m_msgBox->hide();
    connect(m_msgBox, &MsgBox::confirmed, this, &LoginWin::onMsgConfirmed);

    // 注册面板（同样是子控件）+ 入口按钮
    buildRegisterPanel();
    connect(ui->btnRegister, &QPushButton::clicked, this, &LoginWin::onRegister);
}

LoginWin::~LoginWin()
{
    delete ui;
}

void LoginWin::resizeEvent(QResizeEvent* event)
{
    QWidget::resizeEvent(event);
    // 面板始终铺满窗口（小屏 fitWindow 会改尺寸）
    if (m_faceLogin)  m_faceLogin->setGeometry(rect());
    if (m_faceEnroll) m_faceEnroll->setGeometry(rect());
    if (m_registerPanel) m_registerPanel->setGeometry(rect());
    if (m_msgBox && m_msgBox->isVisible()) m_msgBox->setGeometry(rect());
}

void LoginWin::onLogin()
{
    const QString acc = ui->accountEdit->text().trimmed();
    const QString pwd = ui->passwordEdit->text();

    if (acc.isEmpty() || pwd.isEmpty()) {
        ui->errorLabel->setText(QStringLiteral("请输入账号和密码"));
        return;
    }

    UserModel model;
    const UserInfo user = model.verify(acc, pwd);
    if (!user.valid) {
        ui->errorLabel->setText(model.lastError());
        ui->passwordEdit->clear();
        return;
    }

    ui->errorLabel->clear();
    m_pendingMode = PendingLogin;
    m_pendingUser = user;
    m_msgBox->showMessage(QStringLiteral("登录成功"),
                          QStringLiteral("欢迎，%1").arg(user.name));
}

void LoginWin::onMsgConfirmed()
{
    const PendingMode mode = m_pendingMode;
    m_pendingMode = PendingNone;

    if (mode == PendingLogin) {
        emit loginSuccess(m_pendingUser);
    } else if (mode == PendingEnroll) {
        showPasswordPanel();
    }
}

void LoginWin::onFaceLogin()
{
    ui->errorLabel->clear();
    ui->accountEdit->clearFocus();
    ui->passwordEdit->clearFocus();
    showPanel(m_faceLogin);
}

void LoginWin::onFaceEnroll()
{
    ui->errorLabel->clear();
    ui->accountEdit->clearFocus();
    ui->passwordEdit->clearFocus();
    showPanel(m_faceEnroll);
}

void LoginWin::showPasswordPanel()
{
    m_faceLogin->hide();
    m_faceEnroll->hide();
    if (m_registerPanel) m_registerPanel->hide();   // ★ 不隐藏会盖住登录页，点了"没反应"
    ui->loginPanel->show();
    ui->accountEdit->clearFocus();
    ui->passwordEdit->clearFocus();
}

void LoginWin::showPanel(QWidget* panel)
{
    if (!panel)
        return;
    ui->loginPanel->hide();
    m_faceLogin->hide();
    m_faceEnroll->hide();
    if (m_registerPanel) m_registerPanel->hide();
    panel->setGeometry(rect());
    panel->show();
    panel->raise();
}

// ------------------------------------------------------------------
//  注册面板：代码构建（本窗口子控件）
//  ★ linuxfb 上新建 QDialog/QMessageBox 这类顶层窗口会段错误，
//    所以注册界面必须做成 LoginWin 的子控件，靠 showPanel 覆盖显示。
// ------------------------------------------------------------------
void LoginWin::buildRegisterPanel()
{
    m_registerPanel = new QWidget(this);
    m_registerPanel->setObjectName(QStringLiteral("registerPanel"));
    m_registerPanel->setStyleSheet(QStringLiteral("QWidget#registerPanel{background:#141a26;}"));

    auto* lay = new QVBoxLayout(m_registerPanel);
    lay->setContentsMargins(44, 22, 44, 22);
    lay->setSpacing(8);

    auto* title = new QLabel(QStringLiteral("注册新账号"), m_registerPanel);
    title->setStyleSheet(QStringLiteral("color:#e5e7eb; font-size:18px; font-weight:600;"));
    lay->addWidget(title);

    auto* sub = new QLabel(QStringLiteral("账号 2~20 个字符（不含空格），密码至少 3 位。\n注册的账号为「操作员」权限。"), m_registerPanel);
    sub->setWordWrap(true);
    sub->setStyleSheet(QStringLiteral("color:#6b7690; font-size:12px;"));
    lay->addWidget(sub);

    auto makeEdit = [this, lay](const QString& ph, bool pwd) {
        auto* e = new QLineEdit(m_registerPanel);
        e->setPlaceholderText(ph);
        e->setMinimumHeight(30);
        if (pwd) e->setEchoMode(QLineEdit::Password);
        e->setStyleSheet(QStringLiteral(
            "QLineEdit{background:#1b2334; border:1px solid #2c3548; border-radius:6px;"
            "color:#e5e7eb; padding:2px 8px; font-size:13px;}"
            "QLineEdit:focus{border-color:#2f6fed;}"));
        lay->addWidget(e);
        return e;
    };

    m_regAccount = makeEdit(QStringLiteral("账号（如 zhangsan）"), false);
    m_regPwd     = makeEdit(QStringLiteral("密码（至少 3 位）"), true);
    m_regPwd2    = makeEdit(QStringLiteral("确认密码"), true);
    m_regName    = makeEdit(QStringLiteral("姓名（可留空，默认同账号）"), false);

    m_regError = new QLabel(m_registerPanel);
    m_regError->setWordWrap(true);
    m_regError->setStyleSheet(QStringLiteral("color:#e06b6b; font-size:12px;"));
    lay->addWidget(m_regError);

    auto* row = new QHBoxLayout;
    auto* back = new QPushButton(QStringLiteral("返回登录"), m_registerPanel);
    auto* ok   = new QPushButton(QStringLiteral("注册"), m_registerPanel);
    const QString btnStyle = QStringLiteral(
        "QPushButton{font-size:13px; color:#e5e7eb; background:#232a3a; border:1px solid #333c50;"
        "border-radius:6px; padding:4px 14px;} QPushButton:pressed{background:#2f6fed;}");
    back->setStyleSheet(btnStyle);
    ok->setStyleSheet(QStringLiteral(
        "QPushButton{font-size:13px; color:#ffffff; background:#2f6fed; border:none;"
        "border-radius:6px; padding:4px 18px; font-weight:600;} QPushButton:pressed{background:#2456c8;}"));
    row->addWidget(back);
    row->addStretch();
    row->addWidget(ok);
    lay->addLayout(row);

    connect(back, &QPushButton::clicked, this, &LoginWin::showPasswordPanel);
    connect(ok,   &QPushButton::clicked, this, &LoginWin::doRegister);

    // 小屏软键盘
    SoftKeyboard::attach(m_regAccount);
    SoftKeyboard::attach(m_regPwd);
    SoftKeyboard::attach(m_regPwd2);
    SoftKeyboard::attach(m_regName);

    m_registerPanel->hide();
}

void LoginWin::onRegister()
{
    m_regError->clear();
    m_regAccount->clear();
    m_regPwd->clear();
    m_regPwd2->clear();
    m_regName->clear();
    showPanel(m_registerPanel);
}

void LoginWin::doRegister()
{
    const QString acc  = m_regAccount->text().trimmed();
    const QString p1   = m_regPwd->text();
    const QString p2   = m_regPwd2->text();
    const QString name = m_regName->text().trimmed();

    if (acc.isEmpty()) { m_regError->setText(QStringLiteral("请输入账号")); return; }
    if (p1.isEmpty())  { m_regError->setText(QStringLiteral("请输入密码")); return; }
    if (p1 != p2)      { m_regError->setText(QStringLiteral("两次输入的密码不一致")); return; }

    UserModel model;
    const int id = model.add(acc, p1, name, 2);   // 2 = 操作员
    if (id < 0) {
        m_regError->setText(model.lastError());
        return;
    }

    // ★ 两端各有独立数据库（板端/PC 各自的 bin/smarthome.db），
    //   不同步就会出现"板端能登、PC 登不了"。这里把新账号推给另一端。
    const QString nick = name.isEmpty() ? acc : name;
    const QString md5  = Md5Util::md5(p1);
    if (DataSource::instance()->isRemote())
        RemoteClient::instance()->sendUser(acc, md5, nick);      // PC → 板端
    else
        SyncServer::instance()->broadcastUser(acc, md5, nick);   // 板端 → 所有 PC

    // 成功：预填账号密码，回登录页（提示改成绿色，别让用户以为没成功）
    ui->accountEdit->setText(acc);
    ui->passwordEdit->setText(p1);
    ui->errorLabel->clear();
    ui->hintLabel->setText(QStringLiteral("注册成功，可直接登录"));
    ui->hintLabel->setStyleSheet(QStringLiteral("color:#4ade80; font-size:13px;"));
    showPasswordPanel();
}
