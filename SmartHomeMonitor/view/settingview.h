#ifndef SETTINGVIEW_H
#define SETTINGVIEW_H

// 系统设置页：4 路监控通道配置（类型/设备/目录/分片间隔）+ 报警阈值 + 数据同步
#include <QWidget>

class QLineEdit;
class QSpinBox;
class QLabel;
class QPushButton;

namespace Ui { class SettingView; }

class SettingView : public QWidget
{
    Q_OBJECT
public:
    explicit SettingView(QWidget* parent = nullptr);
    ~SettingView() override;

    void loadChannels();   // 从 controller 读配置填表单

private slots:
    void onSave();
    void onConnectRemote();     // "立即连接/断开" 按钮

protected:
    void showEvent(QShowEvent* e) override;   // 每次进页面刷新一次同步状态

private:
    void buildSyncGroup();      // 动态建"数据同步"分组（不改 .ui，两端同一份代码）
    void refreshSyncStatus();   // 刷新来源/状态文字

    Ui::SettingView* ui;

    // 数据同步分组（代码创建，不依赖 .ui）
    QLineEdit*   m_syncHost   = nullptr;
    QSpinBox*    m_syncPort   = nullptr;
    QLabel*      m_syncStatus = nullptr;
    QPushButton* m_syncBtn    = nullptr;
};

#endif // SETTINGVIEW_H
