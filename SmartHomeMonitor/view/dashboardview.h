#ifndef DASHBOARDVIEW_H
#define DASHBOARDVIEW_H

// 主控页：数据卡片 + 最近报警 + 通道状态（P2 接传感器实时刷新）
#include <QWidget>

#include "core/sensorbus.h"

namespace Ui { class DashboardView; }

class DashboardView : public QWidget
{
    Q_OBJECT
public:
    explicit DashboardView(QWidget* parent = nullptr);
    ~DashboardView() override;

    // 刷新报警摘要与通道状态（进入页面 / 有变化时调）
    void refresh();

private slots:
    void onSample(const SensorSample& s);

private:
    void renderEnv(const SensorSample& s);

    Ui::DashboardView* ui;
};

#endif // DASHBOARDVIEW_H
