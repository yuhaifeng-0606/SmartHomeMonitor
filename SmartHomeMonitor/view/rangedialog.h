#ifndef RANGEDIALOG_H
#define RANGEDIALOG_H

#include <QWidget>
#include <QDateTime>
#include <functional>

class QLabel;
class QPushButton;
class QDateTimeEdit;

/*
 * 时间段选择框（按时段批量删除报警 / 录像）。
 *
 * 为什么不用 QDialog：i.MX6ULL linuxfb 上开独立顶层窗口（Qt::Dialog/Qt::Tool）
 * 会段错误（历史坑2）。这里做成父页面内的子控件：半透明遮罩铺满父窗口 +
 * 居中卡片，raise 到最上层，行为等价于模态对话框。
 *
 * 用法：
 *   auto* dlg = new RangeDialog(this);
 *   connect(dlg, &RangeDialog::rangeConfirmed, this, &XxxView::onDeleteRange);
 *   dlg->open("按时段删除报警", 默认开始, 默认结束,
 *             [](const QDateTime& b, const QDateTime& e) { return 预计条数; });
 */
class RangeDialog : public QWidget
{
    Q_OBJECT
public:
    // 区间计数回调：返回该时间段内将被删除的记录条数（0 → 禁用删除按钮）
    using Counter = std::function<int(const QDateTime&, const QDateTime&)>;

    explicit RangeDialog(QWidget* parent = nullptr);

    void open(const QString& title, const QDateTime& begin, const QDateTime& end,
              Counter counter);

signals:
    void rangeConfirmed(const QDateTime& begin, const QDateTime& end);

protected:
    void paintEvent(QPaintEvent* event) override;
    void resizeEvent(QResizeEvent* event) override;

private:
    void layoutCard();
    void refreshHint();
    void applyPreset(int kind);      // 0=近1小时 1=今天 2=近7天

    QWidget*        m_card   = nullptr;
    QLabel*         m_title  = nullptr;
    QLabel*         m_hint   = nullptr;
    QDateTimeEdit*  m_begin  = nullptr;
    QDateTimeEdit*  m_end    = nullptr;
    QPushButton*    m_ok     = nullptr;
    Counter         m_counter;
};

#endif // RANGEDIALOG_H
