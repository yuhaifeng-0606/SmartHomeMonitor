#-------------------------------------------------
# 智能家居监控终端（SmartHomeMonitor）
# 平台：野火 i.MX6ULL + Qt5（开发调试用 Windows MinGW 32 位）
# 依赖：FFmpeg 4.x（视频采集/编码/转封装/回放）+ SQLite3
#-------------------------------------------------

QT       += core gui network serialport
greaterThan(QT_MAJOR_VERSION, 4): QT += widgets

TARGET = SmartHomeMonitor
TEMPLATE = app
CONFIG += c++11

DEFINES += QT_DEPRECATED_WARNINGS

SOURCES += \
    main.cpp \
    video/cencodertoh264.cpp \
    video/ctrancetodest.cpp \
    video/playbackthread.cpp \
    video/surveillancethread.cpp \
    core/logutil.cpp \
    core/md5util.cpp \
    core/settingutil.cpp \
    core/appcontext.cpp \
    core/iconprovider.cpp \
    core/facelogin.cpp \
    data/mysqlite.cpp \
    data/dbinit.cpp \
    model/monitorchannelmodel.cpp \
    model/alarmmodel.cpp \
    model/recordmodel.cpp \
    model/usermodel.cpp \
    controller/monitorcontroller.cpp \
    controller/alarmcontroller.cpp \
    view/mainwin.cpp \
    view/dashboardview.cpp \
    view/monitorview.cpp \
    view/playbackview.cpp \
    view/alarmview.cpp \
    view/envview.cpp \
    view/voiceview.cpp \
    view/settingview.cpp \
    view/facepanel.cpp \
    view/loginwin.cpp \
    view/msgbox.cpp \
    view/rangedialog.cpp \
    core/sensorbus.cpp \
    core/sensorhub.cpp \
    core/syncserver.cpp \
    core/datasource.cpp \
    core/netconfig.cpp \
    core/storagepath.cpp \
    core/audiolink.cpp \
    ai/speechengine.cpp \
    net/remoteclient.cpp \
    net/mqttbridge.cpp \
    net/nfslauncher.cpp

HEADERS += \
    video/cencodertoh264.h \
    video/ctrancetodest.h \
    video/playbackthread.h \
    video/surveillancethread.h \
    core/logutil.h \
    core/md5util.h \
    core/settingutil.h \
    core/appcontext.h \
    core/iconprovider.h \
    core/facelogin.h \
    core/sensorbus.h \
    core/sensorhub.h \
    core/syncprotocol.h \
    core/syncserver.h \
    core/datasource.h \
    core/netconfig.h \
    core/storagepath.h \
    core/audiolink.h \
    ai/speechengine.h \
    net/remoteclient.h \
    net/mqttbridge.h \
    net/nfslauncher.h \
    core/global.h \
    data/mysqlite.h \
    data/dbinit.h \
    model/monitorchannelmodel.h \
    model/alarmmodel.h \
    model/recordmodel.h \
    model/usermodel.h \
    controller/monitorcontroller.h \
    controller/alarmcontroller.h \
    view/mainwin.h \
    view/dashboardview.h \
    view/monitorview.h \
    view/playbackview.h \
    view/alarmview.h \
    view/envview.h \
    view/voiceview.h \
    view/settingview.h \
    view/facepanel.h \
    view/loginwin.h \
    view/msgbox.h \
    view/rangedialog.h \
    view/screenfit.h \
    view/softkeyboard.h

FORMS += \
    view/mainwin.ui \
    view/dashboardview.ui \
    view/monitorview.ui \
    view/playbackview.ui \
    view/alarmview.ui \
    view/envview.ui \
    view/voiceview.ui \
    view/settingview.ui \
    view/loginwin.ui

RESOURCES += \
    qss.qrc \
    images.qrc

# MVC 分层目录加入头文件搜索路径（源码里用 "view/xxx.h" 这类相对引用）
INCLUDEPATH += $$PWD $$PWD/view $$PWD/controller $$PWD/model $$PWD/data $$PWD/core $$PWD/video

#-------------------------------------------------
# SQLite3（Windows 用本地 .lib；Linux 用系统 libsqlite3）
#
# ★ 库路径必须走 $$PWD 绝对路径 + 双引号：
#   1) Qt Creator 默认 shadow build，构建目录不在项目内，
#      相对路径 -Llib 会以构建目录为基准 → 报 "Cannot find -lsqlite3"
#      （命令行就地构建时却正常，所以这个坑只在 Qt Creator 里出现）
#   2) 项目路径含空格（D:\Graduation_project），-L 参数里的空格会被
#      g++ 当分隔符，必须整体加引号，否则照样找不到
#-------------------------------------------------
win32 {
    INCLUDEPATH += "$$PWD/lib"
    LIBS += "-L$$PWD/lib" -lsqlite3
}
unix {
    LIBS += -lsqlite3
}

#-------------------------------------------------
# FFmpeg（Windows 用 ffmpeglib；Linux 用系统 libav*）
# 同上：$$PWD 绝对路径 + 引号，兼容 shadow build 与空格路径
#-------------------------------------------------
win32 {
    INCLUDEPATH += "$$PWD/ffmpeglib/include"
    LIBS += "-L$$PWD/ffmpeglib/lib" -lavcodec -lavdevice -lavfilter \
            -lavformat -lavutil -lswresample -lswscale
}
unix {
    LIBS += -lavcodec -lavformat -lavutil -lswscale -lswresample -lavdevice -lavfilter
}

#-------------------------------------------------
# OpenCV（人脸采集/识别登录，Haar + LBPH）
#   · 板端（unix）：Debian 系统 OpenCV 3.2，含 opencv_face（LBPH）
#   · Windows 调试机不启用（没配 opencvlib），工程照常编译，人脸界面提示"未启用"
#-------------------------------------------------
unix {
    DEFINES += SMARTHOME_HAS_OPENCV
    LIBS += -lopencv_core -lopencv_imgproc -lopencv_objdetect -lopencv_face \
            -lopencv_videoio -lopencv_imgcodecs
}

# 输出到 bin/（与 DLL 同目录，运行时自动加载）
DESTDIR = $$PWD/bin
