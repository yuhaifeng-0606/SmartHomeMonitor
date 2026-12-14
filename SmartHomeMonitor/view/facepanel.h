#ifndef FACEPANEL_H
#define FACEPANEL_H

#include <QWidget>
#include <QImage>
#include <QRect>

class QLabel;
class QPushButton;
class QLineEdit;
class QTimer;

/*
 * 人脸登录 / 人脸采集 两个面板。负责人：余海烽
 *
 * 为什么不做成独立 QDialog：i.MX6ULL 的 linuxfb 上再开一个顶层窗口（Qt::Dialog/
 * Qt::Tool）会段错误（历史坑2）。所以这里做成 LoginWin 的子控件，覆盖在登录窗口上
 * 显示/隐藏，所有反馈都走状态栏文字，**不用 QMessageBox**（那也是顶层窗口）。
 */
class FaceLoginPanel : public QWidget
{
    Q_OBJECT
public:
    explicit FaceLoginPanel(QWidget *parent = nullptr);
    ~FaceLoginPanel();

signals:
    void loginSuccess(const QString &account);   // 连续 3 次识别为同一人
    void back();                                 // 返回账号密码登录

protected:
    void showEvent(QShowEvent *event) override;

private slots:
    void onFrameTick();
    void onRetryClicked();

private:
    void stopCapture();
    void rearm(int costMs);
    void setStatus(const QString &text);

    QLabel      *m_videoLbl;
    QLabel      *m_statusLbl;
    QPushButton *m_retryBtn;
    QPushButton *m_backBtn;
    QTimer      *m_timer;

    QString m_lastHitName;
    int     m_hitCount;
    bool    m_running;      // 采集中（定时器单次触发 + 手动续排）
    int     m_tick;         // 第几次取帧，用来隔帧做 Haar 检测
    QRect   m_lastFace;     // 上次检测到的人脸框（中间帧复用，省检测开销）
    QString m_statusText;   // 状态栏当前文字（相同就不重设，避免整页重排）
};

class FaceEnrollPanel : public QWidget
{
    Q_OBJECT
public:
    explicit FaceEnrollPanel(QWidget *parent = nullptr);
    ~FaceEnrollPanel();

signals:
    void enrolled(const QString &account);
    void back();

protected:
    void showEvent(QShowEvent *event) override;
    void hideEvent(QHideEvent *event) override;

private slots:
    void onStartClicked();
    void onFrameTick();

private:
    void stopCapture();
    void rearm(int costMs);
    void setStatus(const QString &text);

    QLineEdit   *m_accountEdit;
    QLabel      *m_videoLbl;
    QLabel      *m_statusLbl;
    QPushButton *m_startBtn;
    QPushButton *m_backBtn;
    QTimer      *m_timer;

    QList<QImage> m_samples;
    int           m_frameCount;
    int           m_sampleTotal;
    bool          m_running;    // 预览/采集循环在跑
    bool          m_sampling;   // 正在采样（点过"开始采集"）
    int           m_tick;       // 第几次取帧
    QRect         m_lastFace;   // 上次人脸框（中间帧复用）
    QString       m_statusText;
};

#endif // FACEPANEL_H
