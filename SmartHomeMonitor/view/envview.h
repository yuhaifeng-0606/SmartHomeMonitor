#ifndef ENVVIEW_H
#define ENVVIEW_H

// 环境监测页：传感器实时数据
//
// 数据来自 core/SensorHub（独立采集线程），本页只负责渲染：
//   - 收到 sampleReady 就更新对应单元格
//   - validXxx=false 显示"──"（离线），不显示 0 —— 否则看起来像传感器跳变
//   - 告警项标红，正常项绿色，离线灰色
//
// 阈值先写成本文件的常量，二期接到配置表里做成可配。

#include <QWidget>
#include <QColor>

#include "core/sensorbus.h"

namespace Ui { class EnvView; }

class EnvView : public QWidget
{
    Q_OBJECT
public:
    explicit EnvView(QWidget* parent = nullptr);
    ~EnvView() override;

protected:
    void showEvent(QShowEvent* event) override;

private slots:
    void onSample(const SensorSample& s);
    void onBuzzer();
    void onLed(bool on);
    void onFan(bool on);
    void onServo();

private:
    void buildTable();
    void setCell(int row, int col, const QString& text, const QColor& color,
                 bool bold = false);
    void render(const SensorSample& s);
    void renderDeviceRows();

    // 行号（与 buildTable 里的插入顺序一一对应）
    enum Row {
        RowDht = 0, RowSmoke, RowFlame, RowPir, RowRain,
        RowDist, RowLight, RowBuzzer, RowLed, RowRelay, RowFan
    };

    Ui::EnvView* ui;
    bool m_ledOn = false;
    bool m_fanOn = false;
};

#endif // ENVVIEW_H
