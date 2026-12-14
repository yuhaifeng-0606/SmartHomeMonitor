#include "rangedialog.h"

#include <QDateTimeEdit>
#include <QFrame>
#include <QHBoxLayout>
#include <QLabel>
#include <QPainter>
#include <QPushButton>
#include <QVBoxLayout>

namespace {
const char* kEditStyle =
    "QDateTimeEdit { background:#0f1621; color:#d6dce8; border:1px solid #2c3850;"
    " border-radius:4px; padding:2px 6px; min-height:26px; }"
    "QDateTimeEdit::up-button, QDateTimeEdit::down-button { width:18px; }";
}

RangeDialog::RangeDialog(QWidget* parent)
    : QWidget(parent)
{
    setAttribute(Qt::WA_StyledBackground, false);
    setAutoFillBackground(false);
    setVisible(false);

    // ---- 卡片 ----
    m_card = new QFrame(this);
    m_card->setObjectName(QStringLiteral("rangeCard"));
    m_card->setStyleSheet(QStringLiteral(
        "#rangeCard { background:#1b2433; border:1px solid #2c3850; border-radius:8px; }"));
    m_card->setAttribute(Qt::WA_StyledBackground, true);

    QVBoxLayout* vb = new QVBoxLayout(m_card);
    vb->setContentsMargins(12, 10, 12, 10);
    vb->setSpacing(6);

    m_title = new QLabel(m_card);
    m_title->setStyleSheet(QStringLiteral("color:#ffffff; font-size:14px; font-weight:bold;"));
    vb->addWidget(m_title);

    QHBoxLayout* r1 = new QHBoxLayout;
    r1->setSpacing(6);
    QLabel* lb1 = new QLabel(QStringLiteral("开始"), m_card);
    lb1->setStyleSheet(QStringLiteral("color:#8a95ad;"));
    m_begin = new QDateTimeEdit(m_card);
    m_begin->setDisplayFormat(QStringLiteral("yyyy-MM-dd HH:mm"));
    m_begin->setCalendarPopup(false);
    m_begin->setKeyboardTracking(false);
    m_begin->setStyleSheet(QString::fromLatin1(kEditStyle));
    r1->addWidget(lb1);
    r1->addWidget(m_begin, 1);
    vb->addLayout(r1);

    QHBoxLayout* r2 = new QHBoxLayout;
    r2->setSpacing(6);
    QLabel* lb2 = new QLabel(QStringLiteral("结束"), m_card);
    lb2->setStyleSheet(QStringLiteral("color:#8a95ad;"));
    m_end = new QDateTimeEdit(m_card);
    m_end->setDisplayFormat(QStringLiteral("yyyy-MM-dd HH:mm"));
    m_end->setCalendarPopup(false);
    m_end->setKeyboardTracking(false);
    m_end->setStyleSheet(QString::fromLatin1(kEditStyle));
    r2->addWidget(lb2);
    r2->addWidget(m_end, 1);
    vb->addLayout(r2);

    // ---- 快捷范围（小屏上比手调时间快）----
    QHBoxLayout* r3 = new QHBoxLayout;
    r3->setSpacing(6);
    const char* presets[] = { "近1小时", "今天", "近7天" };
    for (int i = 0; i < 3; ++i) {
        QPushButton* b = new QPushButton(QString::fromUtf8(presets[i]), m_card);
        b->setObjectName(QStringLiteral("ghostBtn"));
        b->setCursor(Qt::PointingHandCursor);
        b->setMinimumHeight(24);
        connect(b, &QPushButton::clicked, this, [this, i] { applyPreset(i); });
        r3->addWidget(b);
    }
    r3->addStretch(1);
    vb->addLayout(r3);

    m_hint = new QLabel(m_card);
    m_hint->setWordWrap(true);
    m_hint->setStyleSheet(QStringLiteral("color:#6b7690; font-size:12px;"));
    vb->addWidget(m_hint);

    QHBoxLayout* r4 = new QHBoxLayout;
    r4->addStretch(1);
    QPushButton* cancel = new QPushButton(QStringLiteral("取消"), m_card);
    cancel->setObjectName(QStringLiteral("ghostBtn"));
    cancel->setCursor(Qt::PointingHandCursor);
    m_ok = new QPushButton(QStringLiteral("删除"), m_card);
    m_ok->setObjectName(QStringLiteral("dangerBtn"));
    m_ok->setCursor(Qt::PointingHandCursor);
    r4->addWidget(cancel);
    r4->addWidget(m_ok);
    vb->addLayout(r4);

    connect(cancel, &QPushButton::clicked, this, &RangeDialog::hide);
    connect(m_ok, &QPushButton::clicked, this, [this] {
        if (m_end->dateTime() <= m_begin->dateTime())
            return;
        const QDateTime b = m_begin->dateTime();
        const QDateTime e = m_end->dateTime();
        hide();
        emit rangeConfirmed(b, e);
    });

    connect(m_begin, &QDateTimeEdit::dateTimeChanged, this, [this] { refreshHint(); });
    connect(m_end,   &QDateTimeEdit::dateTimeChanged, this, [this] { refreshHint(); });
}

void RangeDialog::open(const QString& title, const QDateTime& begin, const QDateTime& end,
                       Counter counter)
{
    m_title->setText(title);
    m_counter = counter;
    m_begin->setDateTime(begin);
    m_end->setDateTime(end);

    setGeometry(parentWidget()->rect());
    raise();
    show();
    layoutCard();
    refreshHint();
}

void RangeDialog::applyPreset(int kind)
{
    const QDateTime now = QDateTime::currentDateTime();
    QDateTime b;
    if (kind == 0)
        b = now.addSecs(-3600);
    else if (kind == 1)
        b = QDateTime(QDate::currentDate(), QTime(0, 0));
    else
        b = now.addDays(-7);

    m_begin->setDateTime(b);
    m_end->setDateTime(now);
    refreshHint();
}

void RangeDialog::refreshHint()
{
    const QDateTime b = m_begin->dateTime();
    const QDateTime e = m_end->dateTime();

    if (e <= b) {
        m_hint->setText(QStringLiteral("结束时间必须晚于开始时间"));
        m_hint->setStyleSheet(QStringLiteral("color:#e05252; font-size:12px;"));
        m_ok->setEnabled(false);
        return;
    }
    m_hint->setStyleSheet(QStringLiteral("color:#6b7690; font-size:12px;"));

    if (!m_counter) {
        m_hint->setText(QStringLiteral("删除后不可恢复"));
        m_ok->setEnabled(true);
        return;
    }
    const int n = m_counter(b, e);
    if (n <= 0) {
        m_hint->setText(QStringLiteral("该时间段内没有记录"));
        m_ok->setEnabled(false);
    } else {
        m_hint->setText(QStringLiteral("该时间段内共 %1 条，删除后不可恢复").arg(n));
        m_ok->setEnabled(true);
    }
}

void RangeDialog::layoutCard()
{
    if (!parentWidget() || !m_card)
        return;
    const int pw = parentWidget()->width();
    const int ph = parentWidget()->height();
    const int cw = qMin(420, qMax(300, pw - 24));
    const int ch = qMin(232, qMax(180, ph - 20));
    m_card->setGeometry((pw - cw) / 2, (ph - ch) / 2, cw, ch);
}

void RangeDialog::resizeEvent(QResizeEvent* event)
{
    QWidget::resizeEvent(event);
    layoutCard();
}

void RangeDialog::paintEvent(QPaintEvent* event)
{
    Q_UNUSED(event)
    QPainter p(this);
    p.fillRect(rect(), QColor(0, 0, 0, 150));
}
