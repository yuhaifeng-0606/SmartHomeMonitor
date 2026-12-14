#include "view/msgbox.h"

#include <QLabel>
#include <QPushButton>
#include <QVBoxLayout>
#include <QHBoxLayout>
#include <QPainter>
#include <QResizeEvent>

MsgBox::MsgBox(QWidget *parent)
    : QWidget(parent), m_title(nullptr), m_detail(nullptr), m_btn(nullptr),
      m_cancel(nullptr), m_card(nullptr)
{
    hide();

    m_card = new QWidget(this);
    m_card->setObjectName(QStringLiteral("msgBoxCard"));
    m_card->setStyleSheet(QStringLiteral(
        "QWidget#msgBoxCard{background:#1b2130;border:1px solid #2f6bff;border-radius:10px;}"));

    m_title = new QLabel(m_card);
    m_title->setAlignment(Qt::AlignCenter);
    m_title->setStyleSheet(QStringLiteral("font-size:17px;font-weight:bold;color:#ffffff;"));

    m_detail = new QLabel(m_card);
    m_detail->setAlignment(Qt::AlignCenter);
    m_detail->setWordWrap(true);
    m_detail->setStyleSheet(QStringLiteral("font-size:13px;color:#a8b1c7;"));

    m_btn = new QPushButton(QStringLiteral("确 定"), m_card);
    m_btn->setObjectName(QStringLiteral("primaryBtn"));
    m_btn->setMinimumHeight(30);
    connect(m_btn, &QPushButton::clicked, this, [this]() {
        hide();
        emit confirmed();
    });

    // 取消按钮：只在 showConfirm() 时出现（普通提示不显示）
    m_cancel = new QPushButton(QStringLiteral("取 消"), m_card);
    m_cancel->setObjectName(QStringLiteral("ghostBtn"));
    m_cancel->setMinimumHeight(30);
    m_cancel->hide();
    connect(m_cancel, &QPushButton::clicked, this, [this]() {
        hide();
        emit cancelled();
    });

    QHBoxLayout *btns = new QHBoxLayout;
    btns->setSpacing(10);
    btns->addWidget(m_cancel);
    btns->addWidget(m_btn);

    QVBoxLayout *lay = new QVBoxLayout(m_card);
    lay->setContentsMargins(18, 16, 18, 14);
    lay->setSpacing(10);
    lay->addWidget(m_title);
    lay->addWidget(m_detail, 1);
    lay->addLayout(btns);
}

void MsgBox::showMessage(const QString &title, const QString &detail)
{
    m_cancel->hide();
    m_btn->setText(QStringLiteral("确 定"));
    m_title->setText(title);
    m_detail->setText(detail);
    if (parentWidget())
        setGeometry(parentWidget()->rect());
    layoutCard();
    show();
    raise();
}

void MsgBox::showConfirm(const QString &title, const QString &detail,
                         const QString &okText, const QString &cancelText)
{
    m_cancel->setText(cancelText);
    m_cancel->show();
    m_btn->setText(okText);
    m_title->setText(title);
    m_detail->setText(detail);
    if (parentWidget())
        setGeometry(parentWidget()->rect());
    layoutCard();
    show();
    raise();
}

void MsgBox::layoutCard()
{
    const int pw = width();
    const int ph = height();
    int cw = qMin(pw - 40, 330);
    int ch = 150;
    if (ch > ph - 20)
        ch = ph - 20;
    if (cw < 120) cw = pw;
    m_card->setGeometry((pw - cw) / 2, (ph - ch) / 2, cw, ch);
}

void MsgBox::resizeEvent(QResizeEvent *event)
{
    QWidget::resizeEvent(event);
    layoutCard();
}

void MsgBox::paintEvent(QPaintEvent *event)
{
    Q_UNUSED(event)
    QPainter p(this);
    p.fillRect(rect(), QColor(0, 0, 0, 155));   // 半透明遮罩
}
