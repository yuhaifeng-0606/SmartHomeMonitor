#ifndef MAINWIN_H
#define MAINWIN_H

// 主窗口：左侧导航 + QStackedWidget 页面容器
#include <QWidget>
#include <QList>

namespace Ui { class MainWin; }
class QPushButton;
class QButtonGroup;

class MainWin : public QWidget
{
    Q_OBJECT
public:
    explicit MainWin(QWidget* parent = nullptr);
    ~MainWin() override;

    // 登录后调用：显示用户名 + 按权限刷新导航
    void applySession();

signals:
    void logoutRequested();

private slots:
    void onNavClicked(int index);

private:
    Ui::MainWin* ui;
    QButtonGroup* m_navGroup;
    QList<QPushButton*> m_navBtns;
};

#endif // MAINWIN_H
