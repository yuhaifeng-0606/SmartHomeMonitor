#ifndef FACELOGIN_H
#define FACELOGIN_H

#include <QObject>
#include <QString>
#include <QStringList>
#include <QList>
#include <QImage>
#include <QRect>

/*
 * 人脸采集 + 人脸识别登录（识别逻辑）。
 *
 * 方案（沿用 meetRec / playDemo 已验证实现）：OpenCV Haar 检测人脸 + LBPH 识别，
 * 阈值 60（距离越小越像）。负责人：余海烽
 *
 * 数据存放（都在 exe 同目录）：
 *   样本图   bin/face/dataset/<标签>/000.pgm ...
 *   模型     bin/face/lbph_model.yml
 *   名单     t_face（账号 <-> 标签），通过 MySqlite 读写
 * 核心规则：**识别只看 yml，训练只看 pgm**。
 *
 * 设计说明：本类接口只用 Qt 类型（QImage/QRect），OpenCV 完全封在 Facelogin.cpp 里，
 *   并用 SMARTHOME_HAS_OPENCV 宏守卫。这样没配 OpenCV 的机器（如 Windows 调试机）也能
 *   照常编译链接，人脸相关界面会提示"未启用"。
 */
class FaceLogin : public QObject
{
    Q_OBJECT
public:
    static FaceLogin *instance();

    // ---------------- 环境与摄像头 ----------------
    static bool isAvailable();          // 本机是否编译进了 OpenCV
    bool init();                        // 载入 Haar 分类器 + 已训练 LBPH 模型（第一次调用时做）
    bool openCamera();                  // 打开 0 号摄像头（板=V4L2+MJPG，桌面=DSHOW）
    void closeCamera();
    bool isCameraOpen() const;
    bool grabFrame(QImage *frame);      // 取一帧彩色画面

    // ---------------- 检测 / 裁剪 ----------------
    QList<QRect> detectFaces(const QImage &frame);                  // 返回画面里所有人脸框
    QImage cropFace(const QImage &frame, const QRect &faceRect);    // 抠出人脸并统一成 200x200 灰度

    // ---------------- 采集（注册）----------------
    bool faceAccountExist(const QString &account);   // 该账号是否已经采集过
    int  faceUserCount();                            // 已采集的人数
    // 存样本 + 写 t_face + 全量重训模型；同名表示重新采集（覆盖）
    bool enroll(const QString &account, const QList<QImage> &grayFaces);

    // ---------------- 识别（登录）----------------
    bool recognize(const QImage &grayFace, QString *account, double *distance);

signals:
    void enrollFinished(const QString &account);
    void faceAlreadyEnrolled(const QString &account);   // 该人脸已经采集过（界面上要提示）
    void recognizeSucceeded(const QString &account);
    void recognizeFailed(const QString &err);

private:
    explicit FaceLogin(QObject *parent = nullptr);
    ~FaceLogin();
    Q_DISABLE_COPY(FaceLogin)

    bool retrainModel();                                    // 用 dataset 全量重训并保存 yml
    QString faceDir() const;                                // bin/face
    QString datasetDir(int label) const;                    // bin/face/dataset/<标签>

    class FaceLoginPrivate *d;
};

#endif // FACELOGIN_H
