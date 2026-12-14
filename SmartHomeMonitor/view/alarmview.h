#ifndef ALARMVIEW_H
#define ALARMVIEW_H

// 报警查询页：筛选 + 列表 + 处置（P1 本地触发占位）
#include <QWidget>
#include <QList>
#include <QDateTime>

#include "model/alarmmodel.h"

namespace Ui { class AlarmView; }

class RangeDialog;
class MsgBox;

class AlarmView : public QWidget
{
    Q_OBJECT
public:
    explicit AlarmView(QWidget* parent = nullptr);
    ~AlarmView() override;

    void refresh();

private slots:
    void onHandle();
    void onMisfire();
    void onDelete();
    void onConfirmDelete();                                 // 二次确认弹窗的"删除"
    void onDeleteRange();                                   // 弹出时间段选择
    void onDeleteRangeConfirmed(const QDateTime& b, const QDateTime& e);

private:
    Ui::AlarmView* ui;
    RangeDialog*   m_rangeDlg = nullptr;
    MsgBox*        m_confirm  = nullptr;
    int            m_pendingId = 0;                         // 待确认删除的报警 id
    QList<AlarmRow> m_rows;
};

#endif // ALARMVIEW_H
