#ifndef PLAYBACKVIEW_H
#define PLAYBACKVIEW_H

// 录像回放页：列出 t_record + 选中播放（PlaybackThread 解码）
#include <QWidget>
#include <QList>
#include <QDateTime>

#include "model/recordmodel.h"

class PlaybackThread;
class RangeDialog;
class MsgBox;

namespace Ui { class PlaybackView; }

class PlaybackView : public QWidget
{
    Q_OBJECT
public:
    explicit PlaybackView(QWidget* parent = nullptr);
    ~PlaybackView() override;

    void refreshList();

private slots:
    void onPlayClicked();
    void onPauseClicked();
    void onStopClicked();
    void onDelete();
    void onConfirmDelete();                                 // 二次确认弹窗的"删除"
    void onDeleteRange();                                   // 弹出时间段选择
    void onDeleteRangeConfirmed(const QDateTime& b, const QDateTime& e);
    void onFrame(const QImage& img, double sec);
    void onDuration(double sec);
    void onPlayError(const QString& msg);        // 播放线程报错 → 写到画面上

protected:
    void showEvent(QShowEvent* e) override;      // 每次进页面重刷（板端刚录的才看得到）

private:
    void updatePauseButton(bool paused);   // 暂停/播放 按钮图标+文字切换
    void applySpeed();                     // 把下拉框的倍速下发给线程
    double currentSpeed() const;

    Ui::PlaybackView* ui;
    PlaybackThread* m_thread;
    RangeDialog*    m_rangeDlg = nullptr;
    MsgBox*         m_confirm  = nullptr;
    int             m_pendingId = 0;        // 待确认删除的录像 id
    QString         m_pendingPath;          // 待删文件路径
    QList<RecordRow> m_rows;
    double m_duration;
    bool   m_userSeeking;   // 正在拖进度条：期间不被播放回调改写滑块位置
    bool   m_paused;
};

#endif // PLAYBACKVIEW_H
