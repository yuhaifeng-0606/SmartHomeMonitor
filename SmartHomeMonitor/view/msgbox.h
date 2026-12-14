#ifndef MSGBOX_H
#define MSGBOX_H

#include <QWidget>

class QLabel;
class QPushButton;

/*
 * 窗口内提示弹窗（半透明遮罩 + 居中卡片 + 确定按钮）。
 *
 * 为什么不用 QMessageBox：i.MX6ULL linuxfb 上再开顶层窗口（Qt::Dialog/Qt::Tool）
 * 会段错误（历史坑2）。所以做成父窗口的子控件，铺满父窗口当遮罩，raise 到最上层。
 * 用法：new MsgBox(parentWin) → showMessage(标题, 详情) → 连接 confirmed() 再跳转。
 */
class MsgBox : public QWidget
{
    Q_OBJECT
public:
    explicit MsgBox(QWidget *parent = nullptr);

    // 显示一条提示；点"确定"后发 confirmed() 并隐藏
    void showMessage(const QString &title, const QString &detail);

    // 二次确认：确定/取消两个按钮；确定发 confirmed()，取消发 cancelled()
    void showConfirm(const QString &title, const QString &detail,
                     const QString &okText = QStringLiteral("确定"),
                     const QString &cancelText = QStringLiteral("取消"));

signals:
    void confirmed();
    void cancelled();

protected:
    void paintEvent(QPaintEvent *event) override;
    void resizeEvent(QResizeEvent *event) override;

private:
    void layoutCard();

    QLabel      *m_title;
    QLabel      *m_detail;
    QPushButton *m_btn;
    QPushButton *m_cancel;
    QWidget     *m_card;
};

#endif // MSGBOX_H
