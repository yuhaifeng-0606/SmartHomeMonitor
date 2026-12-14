#ifndef SCREENFIT_H
#define SCREENFIT_H

#include <QWidget>
#include <QApplication>
#include <QScreen>
#include <QFont>
#include <QRect>
#include <QLayout>
#include <QListWidget>
#include <QTableWidget>
#include <QHeaderView>
#include <QAbstractScrollArea>
#include <QScroller>
#include <QPushButton>
#include <QAbstractButton>
#include <QLabel>
#include <QPixmap>
#include <QDebug>
#include <QRegularExpression>
#include <QComboBox>
#include <QLineEdit>
#include <QSpinBox>
#include <QDoubleSpinBox>

/*
 * 小屏自适应工具（480x272 之类）
 *
 * 桌面(屏幕宽 >= 800)完全不动。嵌入式小屏上：
 *   1) 窗口铺满屏幕，并关掉"布局最小尺寸把窗口撑大"的约束
 *   2) 固定尺寸控件 / 字体 / 图标 / 图片，统一按等比系数 s = min(480/1100, 272/750)
 *      缩放（不能横竖分开缩，否则 1100x750 → 480x272 竖着压得太狠，文字会被切掉）
 *   3) 有布局的窗口交给布局重排；没有布局的（绝对定位对话框）按比例缩坐标
 *   4) 懒创建的页面用 fitPage() 在第一次显示时补一次缩放
 *
 * 用法：
 *   顶层窗口构造函数末尾 ScreenFit::fitWindow(this);
 *   切页处 ScreenFit::fitPage(page);   或挂 QStackedLayout::currentChanged
 *
 * 调试：PLAYDEMO_SCREEN=480x272 可在 PC 上假装小屏验收布局
 */
class ScreenFit
{
public:
    static QRect screenRect()
    {
        const QByteArray e = qgetenv("PLAYDEMO_SCREEN");
        if(!e.isEmpty())
        {
            const QList<QByteArray> p = e.split('x');
            if(2 == p.size())
            {
                return QRect(0, 0, p.at(0).toInt(), p.at(1).toInt());
            }
        }
        return QApplication::primaryScreen()->geometry();
    }

    static bool isSmallScreen() { return screenRect().width() < 800; }

    /*
     * QSS 字号全局缩放（一次性）：本项目的 QSS 用 px 写死 font-size（28/15/13px…），
     * QFont::setPointSizeF 优先级低于 QSS，根本改不动，导致卡片/导航文字溢出被裁。
     * 这里按系数把 QSS 里所有 "font-size:NNpx" 替换成 "font-size:NN*s px"，与控件缩放一致。
     * 基准用屏幕宽 / 1280（主窗口设计宽），下限 8px。
     */
    static void scaleAppQss(double s)
    {
        QApplication* app = qobject_cast<QApplication*>(QApplication::instance());
        if(nullptr == app)
        {
            return;
        }
        // 始终从"原始 QSS"出发，按当前窗口的 s 重新缩放（登录窗 s=0.756、主窗 s=0.34 各用各的）
        static QString origQss;
        if(origQss.isEmpty())
        {
            origQss = app->styleSheet();
        }
        if(origQss.isEmpty())
        {
            return;
        }
        if(s >= 1.0)
        {
            app->setStyleSheet(origQss);
            return;
        }

        // ① 尺寸类属性一起缩放：padding / margin / min-max 尺寸 / 圆角
        //    这些是 px 写死不缩放，才是"按钮文字被裁、控件被压扁"的真凶
        //    （QSS 的 min-height 优先级高于 setMinimumSize，relaxConstraints 清不掉）
        auto scalePxList = [s](const QString& val, int minPx) -> QString
        {
            QStringList parts = val.split(QRegularExpression(QStringLiteral("\\s+")),
                                          QString::SkipEmptyParts);
            for(int i=0;i<parts.size();i++)
            {
                const QString& p = parts.at(i);
                if(!p.endsWith(QStringLiteral("px")))
                {
                    continue;
                }
                const int v = p.left(p.size() - 2).toInt();
                if(v <= 0)
                {
                    continue;
                }
                parts[i] = QStringLiteral("%1px").arg(qMax((int)(v * s), minPx));
            }
            return parts.join(QStringLiteral(" "));
        };

        QString qss = origQss;
        QRegularExpression reProp(QStringLiteral(
            "\\b(padding|margin|min-width|min-height|max-width|max-height|border-radius)\\s*:\\s*([^;]+);"));
        QRegularExpressionMatchIterator pit = reProp.globalMatch(qss);
        QString out;
        int last = 0;
        while(pit.hasNext())
        {
            const QRegularExpressionMatch m = pit.next();
            const QString name = m.captured(1);
            int minPx = 1;
            if(name == QStringLiteral("border-radius"))      { minPx = 2; }
            else if(name.startsWith(QStringLiteral("min-")))  { minPx = 10; }
            out += qss.mid(last, m.capturedStart() - last);
            out += QStringLiteral("%1: %2;").arg(name).arg(scalePxList(m.captured(2), minPx));
            last = m.capturedEnd();
        }
        out += qss.mid(last);
        qss = out;

        // ② 字号缩放（分档保底，保留层次）
        QRegularExpression re(QStringLiteral("font-size\\s*:\\s*(\\d+)px"));
        QRegularExpressionMatchIterator it = re.globalMatch(qss);
        out.clear();
        last = 0;
        while(it.hasNext())
        {
            const QRegularExpressionMatch m = it.next();
            const int val = m.captured(1).toInt();
            int nv;
            if(val >= 24)      { nv = qMax((int)(val * s), 14); }
            else if(val >= 16) { nv = qMax((int)(val * s), 13); }
            else               { nv = qMax((int)(val * s), 12); }
            out += qss.mid(last, m.capturedStart() - last);
            out += QStringLiteral("font-size:%1px").arg(nv);
            last = m.capturedEnd();
        }
        out += qss.mid(last);
        app->setStyleSheet(out);
        qDebug() << "QSS 已缩放（字号+尺寸）s=" << s;
    }

    static double& scaleX() { static double v = 1.0; return v; }
    static double& scaleY() { static double v = 1.0; return v; }
    static double& scaleAll() { static double v = 1.0; return v; }

    //设计尺寸 -> 实际尺寸（运行期重新设置 iconSize / 固定尺寸时用它，否则会跳回设计值）
    static QSize sz(int w, int h)
    {
        if(!isSmallScreen())
        {
            return QSize(w, h);
        }
        double s = scaleAll();
        return QSize(qMax((int)(w * s), 12), qMax((int)(h * s), 12));
    }

    //顶层窗口：铺满屏幕 + 一次性缩放
    static void fitWindow(QWidget* win)
    {
        if(nullptr == win)
        {
            return;
        }
        QRect screen = screenRect();
        if(screen.width() >= 800)
        {
            return;                       //桌面大屏  不缩放
        }

        QSize design = win->size();
        if(design.width() <= 0 || design.height() <= 0)
        {
            return;
        }

        double sx = (double)screen.width() / design.width();
        double sy = (double)screen.height() / design.height();
        double s  = (sx < sy) ? sx : sy;   //等比系数
        scaleX() = sx;
        scaleY() = sy;
        scaleAll() = s;

        // QSS 字号按本窗口的 s 缩放（登录窗 0.756 / 主窗 0.34 各用各的）
        scaleAppQss(s);

        if(nullptr != win->layout())
        {
            /*
             * 关键：布局默认把"子控件最小尺寸之和"当窗口最小尺寸，
             * 结果窗口被撑到 1161x420，屏幕只有 480x272 → 右边下边全被切掉。
             * SetNoConstraint 关掉这个约束，窗口才能真被压到屏幕大小。
             */
            win->layout()->setSizeConstraint(QLayout::SetNoConstraint);
            relaxConstraints(win, s);
            win->layout()->activate();
        }
        else
        {
            scaleChildren(win, s);
        }

        //最后再定尺寸，否则会被布局最小尺寸顶回去
        win->setMinimumSize(0, 0);
        win->setMaximumSize(QWIDGETSIZE_MAX, QWIDGETSIZE_MAX);
        win->setGeometry(0, 0, screen.width(), screen.height());

        win->setProperty("_sfitted", true);
        enableTouchScroll(win);          //列表/滚动区支持手指拖拽
        qDebug() << "小屏自适应完成 窗口:" << win->windowTitle()
                 << "s=" << s << "实际尺寸:" << win->size();
    }

    //补缩放一个页面（切页时才 new / 才显示出来的页）
    static void fitPage(QWidget* page)
    {
        if(nullptr == page || !isSmallScreen())
        {
            return;
        }
        if(page->property("_sfitted").toBool())
        {
            return;
        }
        double s = scaleAll();
        if(s >= 1.0)
        {
            return;                       //没做过 fitWindow（桌面）
        }

        if(nullptr != page->layout())
        {
            page->layout()->setSizeConstraint(QLayout::SetNoConstraint);
            relaxConstraints(page, s);
            page->layout()->activate();
        }
        else
        {
            scaleChildren(page, s);
        }
        page->setProperty("_sfitted", true);
        enableTouchScroll(page);
        qDebug() << "小屏自适应补做 页面:" << page->objectName() << "s=" << s;
    }

    /*
     * 表格横向滚动：小屏宽度不够，列要按内容给足宽度、超出部分左右拖看
     * widths 长度不足时，末尾列用默认 90px
     */
    static void enableTableHScroll(QTableWidget* t, const QList<int>& widths)
    {
        if(nullptr == t)
        {
            return;
        }
        t->setHorizontalScrollBarPolicy(Qt::ScrollBarAsNeeded);
        t->setHorizontalScrollMode(QAbstractItemView::ScrollPerPixel);
        t->setWordWrap(false);
        t->horizontalHeader()->setSectionResizeMode(QHeaderView::Interactive);
        t->horizontalHeader()->setStretchLastSection(false);
        for(int c=0;c<t->columnCount();c++)
        {
            const int w = (c < widths.size()) ? widths.at(c) : 90;
            t->setColumnWidth(c, w);
        }
        enableTouchScroll(t);
    }

    /*
     * 给小屏上所有可滚动区域开"手指拖拽"
     * Qt 默认只用鼠标滚轮/滚动条滚动，触摸屏上直接拖内容是不动的（用户反馈"下拉条没法拖、下滑没反应"）。
     * QScroller::grabGesture 之后，手指按住内容上下拖就能滚。
     */
    static void enableTouchScroll(QWidget* root)
    {
        if(nullptr == root || !isSmallScreen())
        {
            return;
        }
        QList<QAbstractScrollArea*> areas = root->findChildren<QAbstractScrollArea*>();
        for(int i = 0; i < areas.size(); i++)
        {
            QAbstractScrollArea *sa = areas.at(i);
            QWidget *vp = sa->viewport();
            if(nullptr == vp || vp->property("_scrollerOn").toBool())
            {
                continue;                       //开过的跳过，避免手势叠加
            }
            QScroller::grabGesture(vp, QScroller::LeftMouseButtonGesture);
            vp->setProperty("_scrollerOn", true);
        }
    }

    //嵌入式小屏上给窗口加右上角 X 关闭按钮（主界面不要调用：会压住"登录"图标）
    static void enableCloseButton(QWidget* win)
    {
        if(nullptr == win || !isSmallScreen())
        {
            return;
        }
        QRect screen = screenRect();

        QPushButton* x = new QPushButton("X", win);
        x->setGeometry(screen.width()-24, 2, 22, 20);
        x->setStyleSheet("QPushButton{background:#e74c3c;color:white;font-size:11px;"
                         "border-radius:3px;padding:0px;} QPushButton:pressed{background:#c0392b;}");
        x->setFocusPolicy(Qt::NoFocus);
        x->raise();
        QObject::connect(x,&QPushButton::clicked,win,&QWidget::close);
    }

private:
    //单个控件的通用缩放：图标 / 图片（字体已由 scaleAppQss 统一缩放 QSS 字号）
    static void scaleOne(QWidget* w, double s)
    {
        if(nullptr == w)
        {
            return;
        }
        // 字体不再用 setFont 缩放：QSS 的 font-size 优先级高于 QFont，setFont 无效，
        // 反而可能把字号压到 6pt 下限导致文字不可见。字号统一交给 scaleAppQss。

        //2) 按钮图标（30x30 / 138x168 / 16x16 这些写死的尺寸）
        QAbstractButton* ab = qobject_cast<QAbstractButton*>(w);
        if(nullptr != ab && ab->iconSize().isValid())
        {
            QSize isz = ab->iconSize();
            ab->setIconSize(QSize(qMax((int)(isz.width() * s), 12),
                                  qMax((int)(isz.height() * s), 12)));
        }

        //3) 按钮文字：本项目 QSS 用 px 写死字号且依赖 color/背景/选中态，
        //   用控件级 setStyleSheet 覆盖会把整段样式抹掉（文字变默认色、深底看不清）。
        //   这里不再覆盖字号，字体交给全局 QFont + 布局重排，QSS 颜色背景保持。

        //4) QLabel 里的静态图片（logo/图标）：控件小了图片不跟着缩就会被裁掉
        QLabel* lb = qobject_cast<QLabel*>(w);
        if(nullptr != lb && !lb->hasScaledContents() && nullptr != lb->pixmap() && !lb->pixmap()->isNull())
        {
            QPixmap pm = *(lb->pixmap());
            if(lb->width() > 0 && lb->height() > 0)
            {
                QSize target = pm.size().scaled(lb->size(), Qt::KeepAspectRatio);
                if(target.isValid() && target != pm.size())
                {
                    lb->setPixmap(pm.scaled(target, Qt::KeepAspectRatio, Qt::SmoothTransformation));
                }
            }
        }
    }

    // 布局自身的边距/间距也按 s 缩：ui 里 leftMargin=24 不缩会白占 48px，
    // 是"底部一排按钮被压成单字"的真凶（控件缩了但布局边距没缩）
    static void scaleLayoutMargins(QLayout* lay, double s)
    {
        if(nullptr == lay)
        {
            return;
        }
        // 每个方向单独处理，判断该方向原有 margin 是否为 0（0 保持 0）
        int l = 0, t = 0, r = 0, b = 0;
        lay->getContentsMargins(&l, &t, &r, &b);
        lay->setContentsMargins(l > 0 ? qMax((int)(l * s), 2) : 0,
                                t > 0 ? qMax((int)(t * s), 2) : 0,
                                r > 0 ? qMax((int)(r * s), 2) : 0,
                                b > 0 ? qMax((int)(b * s), 2) : 0);
        if(lay->spacing() > 0)
        {
            lay->setSpacing(qMax((int)(lay->spacing() * s), 2));
        }
    }

    //布局窗口：解除尺寸限制 + 固定尺寸按 s 缩小 + 递归
    static void relaxConstraints(QWidget* parent, double s)
    {
        // 先缩本层的布局边距
        scaleLayoutMargins(parent->layout(), s);

        const QObjectList& kids = parent->children();
        for(int i=0;i<kids.size();i++)
        {
            QWidget* w = qobject_cast<QWidget*>(kids.at(i));
            if(nullptr == w)
            {
                continue;
            }
            if(w->property("_sfitted").toBool())
            {
                continue;
            }
            // 子控件自己的布局边距也要缩
            scaleLayoutMargins(w->layout(), s);

            bool fixedW = (w->minimumWidth() > 0) && (w->minimumWidth() == w->maximumWidth());
            bool fixedH = (w->minimumHeight() > 0) && (w->minimumHeight() == w->maximumHeight());
            int fw = w->minimumWidth();
            int fh = w->minimumHeight();

            // 卡片等"只有 min-height、无 max 限制"的容器：记录原 min 高度，
            // 缩放后保留最小高度，否则被压到 0 导致内部文字全部消失
            const int origMinH = w->minimumHeight();

            w->setMinimumSize(0, 0);
            w->setMaximumSize(QWIDGETSIZE_MAX, QWIDGETSIZE_MAX);

            if(origMinH > 0 && !fixedH)
            {
                // 卡片保留更大最小高度（内部有标题+数值两行）；其他控件 40px 保底
                const int minH = (w->objectName() == QStringLiteral("card")) ? 60 : 40;
                w->setMinimumHeight(qMax((int)(origMinH * s), minH));
            }

            // 按钮统一最小高度：布局压缩会把按钮压扁到 20px 以下，文字被垂直裁切
            if(!fixedH && qobject_cast<QPushButton*>(w))
            {
                w->setMinimumHeight(qMax((int)(28 * s), 24));
            }

            // 输入类控件（下拉/输入框/数字框）给最小高度，否则被压扁到不可见
            if(!fixedH && (qobject_cast<QComboBox*>(w) || qobject_cast<QLineEdit*>(w)
                           || qobject_cast<QSpinBox*>(w) || qobject_cast<QDoubleSpinBox*>(w)))
            {
                w->setMinimumHeight(qMax((int)(30 * s), 24));
            }

            if(fixedW || fixedH)
            {
                int nw = fixedW ? (int)(fw * s) : w->width();
                int nh = fixedH ? (int)(fh * s) : w->height();
                // 只固定"本来就固定"的维度，另一维交给布局自动分配
                // （否则 navBar 这种"宽固定高自适应"的控件会被连高度一起压成 20px）
                if(fixedW && fixedH)
                {
                    w->setFixedSize(qMax(nw,24), qMax(nh,20));
                }
                else if(fixedW)
                {
                    // 导航栏宽度给小屏保底 90px（放得下"实时监控"等文字）
                    const int minW = (w->objectName() == QStringLiteral("navBar")) ? 90 : 24;
                    w->setFixedWidth(qMax(nw,minW));
                }
                else
                {
                    // 顶部标题栏有 pageTitle + userLabel 两行内容，20px 会裁掉半行文字
                    const int minH = (w->objectName() == QStringLiteral("titleBar")) ? 34 : 20;
                    w->setFixedHeight(qMax(nh,minH));
                }
            }

            scaleOne(w, s);

            //照片墙 / 宫格
            QListWidget* lw = qobject_cast<QListWidget*>(w);
            if(nullptr != lw)
            {
                /*
                 * 宫格的字号不跟着 s 缩（9pt*0.363=3pt 根本看不见），固定 7pt：
                 * 480 宽下一行大约 9px 高，既能读又不会把封面顶出去
                 */
                QFont lf = lw->font();
                lf.setPointSizeF(7.0);
                lw->setFont(lf);
                lw->setWordWrap(false);        // 换行会把文字挤到下一张封面上

                QSize ic = lw->iconSize();
                if(ic.width() > 0 && ic.height() > 0)
                {
                    lw->setIconSize(QSize(qMax((int)(ic.width() * s),20),
                                          qMax((int)(ic.height() * s),24)));
                }
                int textH = lw->fontMetrics().height();
                lw->setGridSize(QSize(lw->iconSize().width() + 8,
                                      lw->iconSize().height() + textH + 12));
                lw->setSpacing(2);
            }

            w->setProperty("_sfitted", true);

            if(nullptr != w->layout())
            {
                relaxConstraints(w, s);
            }
            else
            {
                scaleChildren(w, s);
            }
        }
    }

    //绝对定位窗口：坐标按 sx/sy 拉伸，字体图标按 s 等比
    static void scaleChildren(QWidget* parent, double s)
    {
        const QObjectList& kids = parent->children();
        for(int i=0;i<kids.size();i++)
        {
            QWidget* w = qobject_cast<QWidget*>(kids.at(i));
            if(nullptr == w)
            {
                continue;
            }
            if(w->property("_sfitted").toBool())
            {
                continue;
            }

            QRect g = w->geometry();
            w->setGeometry((int)(g.x() * scaleX()), (int)(g.y() * scaleY()),
                           (int)(g.width() * scaleX()), (int)(g.height() * scaleY()));

            scaleOne(w, s);
            w->setProperty("_sfitted", true);

            scaleChildren(w, s);
        }
    }
};

#endif // SCREENFIT_H
