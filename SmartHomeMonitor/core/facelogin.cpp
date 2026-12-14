#include "core/facelogin.h"
#include "data/mysqlite.h"
#include "core/logutil.h"

#include <QDebug>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QCoreApplication>

// ------------------------------------------------ 私有实现（OpenCV 全封在这里）
#ifdef SMARTHOME_HAS_OPENCV
#include <opencv2/core.hpp>
#include <opencv2/imgproc.hpp>
#include <opencv2/imgcodecs.hpp>
#include <opencv2/objdetect.hpp>
#include <opencv2/face.hpp>
#include <opencv2/videoio.hpp>

class FaceLoginPrivate
{
public:
    bool   inited;
    QString baseDir;                                  // exe 目录/face
    QString modelFile;                                // exe 目录/face/lbph_model.yml
    cv::CascadeClassifier cascade;                    // Haar 人脸检测器
    cv::Ptr<cv::face::LBPHFaceRecognizer> model;      // LBPH 识别模型
    cv::VideoCapture cap;                             // 摄像头

    FaceLoginPrivate() : inited(false) {}
};

namespace {

// QImage(灰度) -> cv::Mat(单通道)，clone 一份避免依赖 QImage 生命周期
cv::Mat qGrayToMat(const QImage &img)
{
    QImage g = img;
    if (g.format() != QImage::Format_Grayscale8)
        g = g.convertToFormat(QImage::Format_Grayscale8);
    if (g.isNull() || g.width() <= 0 || g.height() <= 0)
        return cv::Mat();
    cv::Mat m(g.height(), g.width(), CV_8UC1,
              const_cast<uchar *>(g.constBits()), g.bytesPerLine());
    return m.clone();
}

// cv::Mat(BGR) -> QImage(RGB888)
QImage matBgrToQImage(const cv::Mat &bgr)
{
    if (bgr.empty())
        return QImage();
    cv::Mat rgb;
    cv::cvtColor(bgr, rgb, cv::COLOR_BGR2RGB);
    return QImage(reinterpret_cast<const uchar *>(rgb.data), rgb.cols, rgb.rows,
                  static_cast<int>(rgb.step), QImage::Format_RGB888).copy();
}

// cv::Mat(灰度) -> QImage(Grayscale8)
QImage matGrayToQImage(const cv::Mat &gray)
{
    if (gray.empty())
        return QImage();
    return QImage(reinterpret_cast<const uchar *>(gray.data), gray.cols, gray.rows,
                  static_cast<int>(gray.step), QImage::Format_Grayscale8).copy();
}

} // namespace

#else

// 没配 OpenCV 时的空实现，保证工程照样能编译链接
class FaceLoginPrivate
{
public:
    bool    inited;
    QString baseDir;
    QString modelFile;
    FaceLoginPrivate() : inited(false) {}
};

#endif // SMARTHOME_HAS_OPENCV

// ================================================================ 基本

FaceLogin *FaceLogin::instance()
{
    static FaceLogin inst;
    return &inst;
}

FaceLogin::FaceLogin(QObject *parent)
    : QObject(parent), d(new FaceLoginPrivate())
{
    d->baseDir   = QCoreApplication::applicationDirPath() + "/face";
    d->modelFile = d->baseDir + "/lbph_model.yml";
}

FaceLogin::~FaceLogin()
{
    closeCamera();
    delete d;
    d = nullptr;
}

bool FaceLogin::isAvailable()
{
#ifdef SMARTHOME_HAS_OPENCV
    return true;
#else
    return false;
#endif
}

QString FaceLogin::faceDir() const
{
    return d->baseDir;
}

QString FaceLogin::datasetDir(int label) const
{
    return d->baseDir + QString("/dataset/%1").arg(label);
}

// ================================================================ 有 OpenCV 的实现
#ifdef SMARTHOME_HAS_OPENCV

bool FaceLogin::init()
{
    if (d->inited)
        return true;

    // 0、确保 t_face 存在（老库没有这张表，这里幂等补建；表结构以 guide/schema.sql 为准）
    MySqlite *db = MySqlite::getInstance();
    if (db && db->isOpen()) {
        db->exec(QStringLiteral(
            "CREATE TABLE IF NOT EXISTS t_face ("
            " account TEXT PRIMARY KEY,"
            " label   INTEGER UNIQUE )"));
    }

    // 1、加载 Haar 分类器：先找 exe 同目录，再找板子上历史部署的固定路径
    QString cascadePath = QCoreApplication::applicationDirPath()
                        + "/haarcascade_frontalface_alt2.xml";
    if (!QFile::exists(cascadePath))
        cascadePath = QStringLiteral("/root/playerDemo/haarcascade_frontalface_alt2.xml");
    if (!QFile::exists(cascadePath))
        cascadePath = QStringLiteral("/usr/share/opencv/haarcascades/haarcascade_frontalface_alt2.xml");
    if (!d->cascade.load(cascadePath.toLocal8Bit().constData())) {
        qWarning() << "[FaceLogin] Haar 分类器加载失败:" << cascadePath;
        return false;
    }
    qInfo() << "[FaceLogin] Haar 分类器加载成功:" << cascadePath;

    // 2、加载已训练的模型（还没人采集过就先不加载）
    if (QFile::exists(d->modelFile)) {
        // OpenCV 3.2 用 free function createLBPHFaceRecognizer + load（3.3+ 才改成 ::create/read）
        d->model = cv::face::createLBPHFaceRecognizer(1, 8, 8, 8, 60.0);
        d->model->load(d->modelFile.toLocal8Bit().constData());
        qInfo() << "[FaceLogin] 人脸模型加载成功:" << d->modelFile;
    } else {
        qInfo() << "[FaceLogin] 还没有人脸模型，等第一次采集后再训练";
    }

    d->inited = true;
    return true;
}

bool FaceLogin::openCamera()
{
    if (d->cap.isOpened())
        return true;
#ifdef Q_OS_WIN
    // Windows 优先 DirectShow 后端，打不开退回默认
    if (!d->cap.open(0, cv::CAP_DSHOW))
        d->cap.open(0);
#else
    // 板子：V4L2 + MJPG（YUYV 未压缩会 USB 带宽不够），小分辨率保证检测速度
    d->cap.open(0, cv::CAP_V4L2);
    if (d->cap.isOpened()) {
        d->cap.set(cv::CAP_PROP_FOURCC, cv::VideoWriter::fourcc('M', 'J', 'P', 'G'));
        d->cap.set(cv::CAP_PROP_FRAME_WIDTH, 320);
        d->cap.set(cv::CAP_PROP_FRAME_HEIGHT, 240);
    }
#endif
    if (!d->cap.isOpened()) {
        qWarning() << "[FaceLogin] 摄像头打开失败";
        return false;
    }
    return true;
}

void FaceLogin::closeCamera()
{
    if (d->cap.isOpened())
        d->cap.release();
}

bool FaceLogin::isCameraOpen() const
{
    return d->cap.isOpened();
}

bool FaceLogin::grabFrame(QImage *frame)
{
    if (!d->cap.isOpened())
        return false;

    cv::Mat bgr;
    d->cap.read(bgr);
    if (bgr.empty())
        return false;

    if (frame)
        *frame = matBgrToQImage(bgr);
    return true;
}

QList<QRect> FaceLogin::detectFaces(const QImage &frame)
{
    QList<QRect> result;
    if (!d->inited && !init())
        return result;
    if (d->cascade.empty())
        return result;

    QImage g = (frame.format() == QImage::Format_Grayscale8)
             ? frame
             : frame.convertToFormat(QImage::Format_Grayscale8);
    cv::Mat gray = qGrayToMat(g);
    if (gray.empty())
        return result;

    // 板端实测（i.MX6ULL 528MHz 单核）：detectMultiScale 在 320x240 上 157ms、
    // 降到 160x120 上 34ms。UI 线程里不做降采样根本跑不动（采集页整页卡顿的真凶）。
    // 所以缩一半检测，框按 2 倍还原；小图上补一次直方图均衡，弱光更稳。
    const double k = (gray.cols >= 80 && gray.rows >= 80) ? 0.5 : 1.0;
    cv::Mat small;
    cv::resize(gray, small, cv::Size(), k, k, cv::INTER_AREA);
    cv::equalizeHist(small, small);

    const int minFace = (int)(40 * k);      // 320x240 下人脸约 40px 起
    std::vector<cv::Rect> faces;
    d->cascade.detectMultiScale(small, faces, 1.2, 5, 0,
                                cv::Size(qMax(minFace, 20), qMax(minFace, 20)));
    for (size_t i = 0; i < faces.size(); ++i) {
        result.append(QRect((int)(faces[i].x / k), (int)(faces[i].y / k),
                            (int)(faces[i].width / k), (int)(faces[i].height / k)));
    }
    return result;
}

QImage FaceLogin::cropFace(const QImage &frame, const QRect &faceRect)
{
    QImage g = (frame.format() == QImage::Format_Grayscale8)
             ? frame
             : frame.convertToFormat(QImage::Format_Grayscale8);
    cv::Mat gray = qGrayToMat(g);
    if (gray.empty())
        return QImage();

    cv::Rect r(faceRect.x(), faceRect.y(), faceRect.width(), faceRect.height());
    r &= cv::Rect(0, 0, gray.cols, gray.rows);
    if (r.width <= 0 || r.height <= 0)
        return QImage();

    // 直方图均衡化抗光照，再统一成 200x200
    cv::Mat face = gray(r).clone();
    cv::Mat eq, out;
    cv::equalizeHist(face, eq);
    cv::resize(eq, out, cv::Size(200, 200));
    return matGrayToQImage(out);
}

bool FaceLogin::faceAccountExist(const QString &account)
{
    MySqlite *db = MySqlite::getInstance();
    if (!db || !db->isOpen())
        return false;
    return db->queryInt(QStringLiteral("SELECT COUNT(*) FROM t_face WHERE account=?"),
                        { account }, 0) > 0;
}

int FaceLogin::faceUserCount()
{
    MySqlite *db = MySqlite::getInstance();
    if (!db || !db->isOpen())
        return 0;
    return db->queryInt(QStringLiteral("SELECT COUNT(*) FROM t_face"), {}, 0);
}

bool FaceLogin::enroll(const QString &account, const QList<QImage> &grayFaces)
{
    if (account.isEmpty() || grayFaces.isEmpty())
        return false;
    if (!init())
        return false;

    MySqlite *db = MySqlite::getInstance();
    if (!db || !db->isOpen()) {
        qWarning() << "[FaceLogin] 数据库未打开";
        return false;
    }

    // 1、这个账号采集过没有？采集过就复用原标签（重新采集=覆盖）
    int label = db->queryInt(QStringLiteral("SELECT label FROM t_face WHERE account=?"),
                             { account }, -1);
    if (label >= 0) {
        QDir(datasetDir(label)).removeRecursively();
        qInfo() << "[FaceLogin] 该账号已采集过，覆盖重采，标签:" << label;
        emit faceAlreadyEnrolled(account);
    } else {
        // 2、没采集过 → 分配新标签 = 当前最大标签 + 1（没人时用 0）
        int maxLabel = db->queryInt(QStringLiteral("SELECT COALESCE(MAX(label),-1) FROM t_face"),
                                    {}, -1);
        label = maxLabel + 1;
        if (!db->exec(QStringLiteral("INSERT INTO t_face(account,label) VALUES(?,?)"),
                      { account, label })) {
            qWarning() << "[FaceLogin] 写 t_face 失败:" << db->lastError();
            return false;
        }
    }

    // 3、样本落盘：bin/face/dataset/<标签>/000.pgm ...
    QDir().mkpath(datasetDir(label));
    int saved = 0;
    for (int i = 0; i < grayFaces.size(); ++i) {
        cv::Mat m = qGrayToMat(grayFaces.at(i));
        if (m.empty())
            continue;
        const QString imgPath = QString("%1/%2.pgm")
                .arg(datasetDir(label)).arg(i, 3, 10, QChar('0'));
        if (cv::imwrite(imgPath.toLocal8Bit().constData(), m))
            ++saved;
    }
    qInfo() << "[FaceLogin] 样本保存完成，标签:" << label << "数量:" << saved;
    if (saved == 0)
        return false;

    // 4、全量重训并保存模型
    if (!retrainModel())
        return false;

    emit enrollFinished(account);
    return true;
}

bool FaceLogin::retrainModel()
{
    MySqlite *db = MySqlite::getInstance();
    if (!db || !db->isOpen())
        return false;

    // 1、从 t_face 拿所有人（账号 + 标签）
    const QueryResult rows = db->query(QStringLiteral("SELECT account,label FROM t_face ORDER BY label"));
    if (!rows.ok)
        return false;

    if (rows.rows.isEmpty()) {
        qInfo() << "[FaceLogin] 没有任何人脸用户，无需训练";
        d->model.release();
        return true;
    }

    // 2、把每个人的 dataset 目录下的 pgm 全读出来
    std::vector<cv::Mat> images;
    std::vector<int> labels;
    for (const QStringList &row : rows.rows) {
        const QString account = row.value(0);
        const int     label   = row.value(1).toInt();

        QDir dir(datasetDir(label));
        const QStringList files = dir.entryList(QStringList() << "*.pgm", QDir::Files, QDir::Name);
        for (const QString &f : files) {
            cv::Mat img = cv::imread(dir.filePath(f).toLocal8Bit().constData(),
                                     cv::IMREAD_GRAYSCALE);
            if (!img.empty()) {
                images.push_back(img);
                labels.push_back(label);
            }
        }
        qInfo() << "[FaceLogin] 训练样本 账号:" << account
                << "标签:" << label << "样本数:" << files.size();
    }

    if (images.empty()) {
        qWarning() << "[FaceLogin] 没读到任何样本，训练失败";
        return false;
    }

    // 3、重新训练并覆盖保存 yml
    d->model = cv::face::createLBPHFaceRecognizer(1, 8, 8, 8, 60.0);
    d->model->train(images, labels);
    d->model->save(d->modelFile.toLocal8Bit().constData());
    qInfo() << "[FaceLogin] LBPH 模型训练保存成功，样本总数:" << (int)images.size();
    return true;
}

bool FaceLogin::recognize(const QImage &grayFace, QString *account, double *distance)
{
    if (account)
        account->clear();
    if (distance)
        *distance = 0;

    if (grayFace.isNull())
        return false;
    if (!d->inited && !init())
        return false;
    if (d->model.empty()) {
        emit recognizeFailed(QStringLiteral("还没有人采集过人脸"));
        return false;
    }

    cv::Mat face = qGrayToMat(grayFace);
    if (face.empty())
        return false;

    int    label = -1;
    double dist  = 0;
    try {
        d->model->predict(face, label, dist);
    } catch (std::exception &e) {
        qWarning() << "[FaceLogin] 人脸识别异常:" << e.what();
        return false;
    }

    if (label < 0)      // 距离超过阈值 → 不认识
        return false;

    MySqlite *db = MySqlite::getInstance();
    if (!db || !db->isOpen())
        return false;
    const QString who = db->queryColumn(QStringLiteral("SELECT account FROM t_face WHERE label=?"),
                                        { label }).value(0);
    if (who.isEmpty())
        return false;

    if (account)
        *account = who;
    if (distance)
        *distance = dist;
    return true;
}

#else   // ================================================================ 没有 OpenCV 的空实现

bool FaceLogin::init()                                    { return false; }
bool FaceLogin::openCamera()                              { return false; }
void FaceLogin::closeCamera()                             { }
bool FaceLogin::isCameraOpen() const                      { return false; }
bool FaceLogin::grabFrame(QImage *frame)                  { Q_UNUSED(frame) return false; }
QList<QRect> FaceLogin::detectFaces(const QImage &f)      { Q_UNUSED(f) return QList<QRect>(); }
QImage FaceLogin::cropFace(const QImage &f, const QRect &r){ Q_UNUSED(f) Q_UNUSED(r) return QImage(); }
bool FaceLogin::faceAccountExist(const QString &account)  { Q_UNUSED(account) return false; }
int  FaceLogin::faceUserCount()                           { return 0; }
bool FaceLogin::enroll(const QString &account, const QList<QImage> &faces)
{
    Q_UNUSED(account) Q_UNUSED(faces)
    return false;
}
bool FaceLogin::recognize(const QImage &face, QString *account, double *distance)
{
    Q_UNUSED(face) Q_UNUSED(account) Q_UNUSED(distance)
    return false;
}
bool FaceLogin::retrainModel()                            { return false; }

#endif // SMARTHOME_HAS_OPENCV
