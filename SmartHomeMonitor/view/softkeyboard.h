#ifndef SOFTKEYBOARD_H
#define SOFTKEYBOARD_H

#include <QWidget>
#include <QGridLayout>
#include <QPushButton>
#include <QLineEdit>
#include <QApplication>
#include <QScreen>
#include <QList>
#include <QEvent>
#include <QKeyEvent>

// 嵌入式软键盘：板子没有物理键盘  点击输入框自动弹出  按键输入到该输入框
// 设计要点（linuxfb 实测）：
//   1. 不能创建独立顶层窗口（Qt::Tool / Qt::Window 都会段错误）—— 只能做目标窗口的子控件
//   2. 不用 Q_OBJECT（头文件里定义 + moc 在该环境下不稳定），按键全部用 lambda 连接
// 用法：创建输入框后调用 SoftKeyboard::attach(输入框指针);
class SoftKeyboard : public QWidget
{
public:
    explicit SoftKeyboard(QWidget* parent = nullptr) : QWidget(parent)
    {
        this->target = nullptr;
        this->caps = false;
        this->initKeys();
        this->hide();
    }

    // 给输入框装上焦点监听
    static void attach(QLineEdit* edit)
    {
        if(nullptr == edit)
        {
            return;
        }
        QWidget* top = edit->window();
        if(nullptr == top)
        {
            return;
        }

        SoftKeyboard* kb = nullptr;
        const QObjectList& kids = top->children();
        for(int i=0;i<kids.size();i++)
        {
            kb = dynamic_cast<SoftKeyboard*>(kids.at(i));
            if(nullptr != kb)
            {
                break;
            }
        }
        if(nullptr == kb)
        {
            kb = new SoftKeyboard(top);
        }
        edit->installEventFilter(kb);
    }

protected:
    bool eventFilter(QObject* watched, QEvent* event) override
    {
        if(QEvent::FocusIn == event->type())
        {
            QLineEdit* le = qobject_cast<QLineEdit*>(watched);
            if(nullptr != le)
            {
                this->target = le;
                this->showKeyboard();
            }
        }
        else if(QEvent::MouseButtonPress == event->type())
        {
            // 输入框已有焦点时再点一下不会产生 FocusIn，手动重弹
            QLineEdit* le = qobject_cast<QLineEdit*>(watched);
            if(nullptr != le)
            {
                this->target = le;
                this->showKeyboard();
            }
        }
        else if(QEvent::FocusOut == event->type() || QEvent::Hide == event->type())
        {
            this->hide();
        }
        return QWidget::eventFilter(watched, event);
    }

private:
    void initKeys()
    {
        QGridLayout* g = new QGridLayout(this);
        g->setSpacing(1);
        g->setMargin(1);

        // 第 0 行：整行收起栏
        QPushButton* hideB = this->makeFuncBtn("▼ 收起键盘");
        hideB->setStyleSheet("background:#5a7a9a;color:white;font-size:11px;");
        connect(hideB,&QPushButton::clicked,[this](){ this->hide(); });
        g->addWidget(hideB,0,0,1,10);

        // 数字行 + 字母三行
        static const char* rows[4] = {"1234567890","qwertyuiop","asdfghjkl","zxcvbnm"};
        for(int r=0;r<4;r++)
        {
            QString line = QString::fromLatin1(rows[r]);
            for(int c=0;c<line.size();c++)
            {
                QPushButton* b = this->makeFuncBtn(line.mid(c,1));
                connect(b,&QPushButton::clicked,[this,b](){ this->input(b->text()); });
                g->addWidget(b,r+1,c);
                if(r>0)
                {
                    this->letterBtns.append(b);
                }
            }
        }

        // 退格
        QPushButton* bk = this->makeFuncBtn("退格");
        connect(bk,&QPushButton::clicked,[this](){ if(this->target) this->target->backspace(); });
        g->addWidget(bk,4,9);

        // 大小写 + 空格
        QPushButton* capsB = this->makeFuncBtn("大写");
        connect(capsB,&QPushButton::clicked,[this](){ this->toggleCaps(); });
        g->addWidget(capsB,5,7,1,2);

        QPushButton* sp = this->makeFuncBtn("空格");
        connect(sp,&QPushButton::clicked,[this](){ this->input(" "); });
        g->addWidget(sp,5,9);

        // 第 6 行：符号行（路径 /dev/video0、RTSP rtsp://x.x.x.x:554 都要用到 / : . 等）
        static const char* syms = "/.:-_~@#$%^";
        for(int c=0;c<10;c++)
        {
            QPushButton* sb = this->makeFuncBtn(QString(QChar::fromLatin1(syms[c])));
            connect(sb,&QPushButton::clicked,[this,sb](){ this->input(sb->text()); });
            g->addWidget(sb,6,c);
        }

        // 完成/登录：模拟回车，触发输入框 returnPressed（键盘挡住登录按钮时用它）
        QPushButton* done = this->makeFuncBtn("完成");
        done->setStyleSheet("background:#2f6bff;color:white;font-size:11px;padding:0px;");
        connect(done,&QPushButton::clicked,[this](){
            if(this->target)
            {
                QKeyEvent press(QEvent::KeyPress, Qt::Key_Return, Qt::NoModifier);
                QApplication::sendEvent(this->target, &press);
                QKeyEvent release(QEvent::KeyRelease, Qt::Key_Return, Qt::NoModifier);
                QApplication::sendEvent(this->target, &release);
            }
            this->hide();
        });
        g->addWidget(done,5,0,1,7);
    }

    QPushButton* makeFuncBtn(const QString& text)
    {
        QPushButton* b = new QPushButton(text, this);
        b->setMinimumHeight(16);
        b->setFocusPolicy(Qt::NoFocus);   // 不抢输入框焦点（否则点一下键盘就收起）
        // 按下反馈：正常深色、按下变亮蓝，反馈明显
        b->setStyleSheet(QStringLiteral(
            "QPushButton{font-size:11px;padding:0px;background:#2a3247;color:#dbe3f0;"
            "border:1px solid #38425c;border-radius:3px;}"
            "QPushButton:pressed{background:#2f6bff;color:#ffffff;border:1px solid #6d9bff;}"));
        return b;
    }

    void input(const QString& s)
    {
        if(nullptr != this->target)
        {
            this->target->insert(s);
        }
    }

    void toggleCaps()
    {
        this->caps = !this->caps;
        for(int i=0;i<this->letterBtns.size();i++)
        {
            QPushButton* b = this->letterBtns.at(i);
            b->setText(this->caps ? b->text().toUpper() : b->text().toLower());
        }
    }

    // 贴父窗口底部（约 55% 高），露出上面的输入框
    void showKeyboard()
    {
        QWidget* p = this->parentWidget();
        QRect scr = QApplication::primaryScreen()->geometry();
        int pw = (nullptr != p && p->width() > 0) ? p->width() : scr.width();
        int ph = (nullptr != p && p->height() > 0) ? p->height() : scr.height();
        int kh = ph * 68 / 100;
        this->setGeometry(0, ph - kh, pw, kh);
        this->show();
        this->raise();
    }

    QLineEdit* target;
    bool caps;
    QList<QPushButton*> letterBtns;
};

#endif // SOFTKEYBOARD_H
