#ifndef MONITORVIEW_H
#define MONITORVIEW_H

// 实时监控页：多路预览 + 通道开关 + 分屏切换
#include <QWidget>
#include <QLabel>
#include <QMap>
#include <QSet>

class QComboBox;

namespace Ui { class MonitorView; }

class MonitorView : public QWidget
{
    Q_OBJECT
public:
    explicit MonitorView(QWidget* parent = nullptr);
    ~MonitorView() override;

    // 外部把通道状态同步进来（启动时 + 状态变化时）
    void refreshChannelStates();

private slots:
    void onFrame(int channel, const QImage& img);

private:
    QLabel* labelFor(int channel);
    void applyLayoutMode(bool fourSplit);
    void refreshSingleCell();          // 单画面格子的占位文字（未开启 / 连接中）

    Ui::MonitorView* ui;
    QComboBox* m_singleCombo;          // 单画面模式下的通道选择
    QMap<int, QLabel*> m_labels;
    QSet<int> m_activeChannels;   // 本页认为"开启中"的通道（独立于 controller 状态，避免残留帧覆盖）
    bool m_singleMode;            // true=单画面（1 号格显示下拉选中的通道）
    int  m_singleCh;              // 单画面当前显示哪个通道
};

#endif // MONITORVIEW_H
