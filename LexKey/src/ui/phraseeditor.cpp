#include "ui/phraseeditor.h"








#include "ui/stylesheets.h"

#include <QApplication>
#include <QScreen>
#include <QDir>
#include <QFileInfo>
#include <QImageReader>
#include <QKeyEvent>
#include <QLabel>
#include <QMimeData>
#include <QPlainTextEdit>
#include <QVBoxLayout>
#include <QHBoxLayout>
#include <QPushButton>
#include <QTextBrowser>
#include <QTextOption>
#include <QUrl>
#include <QWidget>

class QWidget;

// “如何更高级地输入？”帮助窗口，在 parent 右下方 30px 处打开，关闭后自动销毁
void showAdvancedInputHelp(QWidget *parent);

namespace {

// 资源管理器里复制的文件在剪贴板里只有文件 URL、没有文本，QPlainTextEdit 默认粘不进任何东西，
// 这里转成 <img>/<file> 标签。路径里的空格不用加引号，parseFileTag 只去首尾空白
class PhraseTextEdit : public QPlainTextEdit {
  public:
    using QPlainTextEdit::QPlainTextEdit;

  protected:
    bool canInsertFromMimeData(const QMimeData *source) const override {
        return isLocalFiles(source) || QPlainTextEdit::canInsertFromMimeData(source);
    }

    void insertFromMimeData(const QMimeData *source) override {
        if (!isLocalFiles(source)) {
            QPlainTextEdit::insertFromMimeData(source);
            return;
        }
        // 和悬停提示能画出来的图片保持一致，所以按 QImageReader 支持的格式认图片
        static const QList<QByteArray> imageFormats = QImageReader::supportedImageFormats();
        QString tags;
        for (const QUrl &url : source->urls()) {
            const QString path = QDir::toNativeSeparators(url.toLocalFile());
            const bool isImg = imageFormats.contains(QFileInfo(path).suffix().toLower().toLatin1());
            tags += QString(isImg ? "<img %1>" : "<file %1>").arg(path);
        }
        textCursor().insertText(tags);
        ensureCursorVisible();
    }

  private:
    static bool isLocalFiles(const QMimeData *source) {
        if (!source->hasUrls()) return false;
        const QList<QUrl> urls = source->urls();
        if (urls.isEmpty()) return false;
        for (const QUrl &url : urls)
            if (!url.isLocalFile()) return false;
        return true;
    }
};

} // namespace

QPlainTextEdit *createPhraseTextEdit(QWidget *parent) { return new PhraseTextEdit(parent); }


namespace {

// 帮助窗口里按 Esc 不关闭窗口
class NoEscWidget : public QWidget {
  public:
    using QWidget::QWidget;

  protected:
    void keyPressEvent(QKeyEvent *event) override {
        if (event->key() == Qt::Key_Escape) {
            event->accept();
            return;
        }
        QWidget::keyPressEvent(event);
    }
};

const char *const kHelpStyle = R"(
    <style>
      body{
        color:#222222;
        font-family: "Noto Sans SC","Segoe UI","Microsoft YaHei",sans-serif;
        font-size:14px;
        line-height:1.55;
      }
      h2{
        margin:0 0 10px 0;
        font-size:20px;
      }
      h3{
        margin:18px 0 8px 0;
        font-size:16px;
      }
      p{
        margin:6px 0;
      }
      table{
        border-collapse:collapse;
        width:100%;
      }
      th,td{
        border:1px solid #dddddd;
        padding:6px 8px;
        text-align:left;
        vertical-align:top;
      }
      th{
        background:#f3f5f7;
      }
      code{
        color:#9a3412;
        background:#fff3e8;
        padding:1px 4px;
        border-radius:3px;
        font-family:"Consolas","Noto Sans SC",monospace;
      }
      ol{
        margin-top:6px;
        padding-left:22px;
      }
    </style>
)";

const char *const kBasicTutorial = R"(
    <h2>什么是高级输入？</h2>
    <p>在短语中插入标签，让语钥除了输入文字，还能按键、停顿、粘贴图片/文件。</p>

    <h3>常用写法</h3>
    <table>
      <tr><th>写法</th><th>效果</th></tr>
      <tr><td><code>&lt;img 图片路径&gt;</code></td><td>粘贴图片</td></tr>
      <tr><td><code>&lt;file 文件路径&gt;</code></td><td>粘贴文件</td></tr>
      <tr><td><code>&lt;Enter&gt;</code></td><td>按回车。相当于您在键盘按下回车键</td></tr>
      <tr><td><code>&lt;sleep&gt;</code></td><td>停顿1秒</td></tr>
      <tr><td><code>&lt;sleep 2s&gt;</code></td><td>停顿2秒</td></tr>
      <tr><td><code>&lt;press A&gt;</code></td><td>按单个按键</td></tr>
      <tr><td><code>&lt;press Ctrl+Shift+A&gt;</code></td><td>按组合快捷键</td></tr>
    </table>

    <h3>使用示例（以微信为例）</h3>
    <p>写法1：<br>
      <code>感谢使用语钥！&lt;Enter&gt;如果觉得好用记得点个Star！&lt;Enter&gt;</code>
    </p>
    <p>效果：连发两条消息，</p>
    <ol>
      <li>第一条为“感谢使用语钥！”。</li>
      <li>第二条为“如果觉得好用记得点个Star！”。</li>
    </ol>
    <p>写法2：<br>
      <code>输入图片&lt;Enter&gt;&lt;img C:\图片.png&gt;&lt;Enter&gt;&lt;sleep&gt;输入结束&lt;Enter&gt;</code>
    </p>
    <p>效果：连发三条消息，</p>
    <ol>
      <li>第一条为“输入图片”。</li>
      <li>第二条为图片。</li>
      <li>停顿1秒。微信上传图片需要时间，因此可以使用<code>&lt;sleep&gt;</code>手动指定停顿时间，等待图片上传完成后再执行后续操作，防止文字与图片顺序错乱。</li>
      <li>第三条为“输入结束”。</li>
    </ol>

    <h3>补充规则</h3>
    <ol>
      <li>如果标签不符合规则，会原样输入。</li>
      <li>如果想原样输入<code>&lt;Enter&gt;</code>，请写成<code>\&lt;Enter&gt;</code>。</li>
      <li>标签不区分大小写。也就是说<code>&lt;Enter&gt;</code>可以写成<code>&lt;enter&gt;</code>。</li>
      <li>每执行一次高级输入，会按照设置里的“高级输入间隔”停顿一下。</li>
    </ol>

    <p><a href="lexkey://full-tutorial">查看更完整的教程</a></p>
)";

const char *const kFullTutorial = R"(
    <p><a href="lexkey://basic-tutorial">↩返回基础教程</a></p>

    <h3>&lt;press&gt;相关</h3>
    <p>可以写成<code>&lt;Enter&gt;</code>这种简写的按键：</p>
    <table>
      <tr><th>按键</th><th>别名</th><th>说明</th></tr>
      <tr><td><code>Enter</code></td><td><code>Return</code></td><td>回车键</td></tr>
      <tr><td><code>Space</code></td><td>无</td><td>空格键</td></tr>
      <tr><td><code>Tab</code></td><td>无</td><td>Tab键</td></tr>
      <tr><td><code>Esc</code></td><td><code>Escape</code></td><td>Esc键</td></tr>
      <tr><td><code>Backspace</code></td><td>无</td><td>退格键</td></tr>
      <tr><td><code>Insert</code></td><td><code>Ins</code></td><td>Insert键</td></tr>
      <tr><td><code>Left</code></td><td>无</td><td>左方向键</td></tr>
      <tr><td><code>Right</code></td><td>无</td><td>右方向键</td></tr>
      <tr><td><code>Up</code></td><td>无</td><td>上方向键</td></tr>
      <tr><td><code>Down</code></td><td>无</td><td>下方向键</td></tr>
      <tr><td><code>Ctrl</code></td><td><code>Control</code></td><td>Ctrl键</td></tr>
      <tr><td><code>Shift</code></td><td>无</td><td>Shift键</td></tr>
      <tr><td><code>Alt</code></td><td>无</td><td>Alt键</td></tr>
      <tr><td><code>Win</code></td><td><code>Meta</code>、<code>Windows</code></td><td>Windows键</td></tr>
    </table><br>
    <p>只能写在<code>&lt;press ...&gt;</code>里的按键：</p>
    <table>
      <tr><th>按键</th><th>说明</th></tr>
      <tr><td><code>A</code>~<code>Z</code></td><td>无</td></tr>
      <tr><td><code>0</code>~<code>9</code></td><td>无</td></tr>
      <tr><td><code>F1</code>~<code>F24</code></td><td>无</td></tr>
      <tr><td><code>=</code> <code>-</code> <code>[</code> <code>]</code> <code>;</code> <code>'</code> <code>,</code> <code>.</code> <code>/</code> <code>\</code> <code>`</code></td><td>不用按Shift就能打出来的标点键。例如<code>&lt;press Ctrl+Shift+=&gt;</code></td></tr>
      <tr><td>组合快捷键</td><td>例如<code>&lt;press Ctrl+Shift+A&gt;</code></td></tr>
      <tr><td>上面提到的可以简写的所有按键</td><td>例如<code>&lt;press Enter&gt;</code></td></tr>
    </table><br>
    <p>组合快捷键说明：</p>
    <ol>
      <li>修饰键可以写<code>Ctrl</code>（可以写成<code>Control</code>）、<code>Shift</code>、<code>Alt</code>、<code>Win</code>（可以写成<code>Meta</code>或<code>Windows</code>）。</li>
      <li>修饰键的顺序无所谓。</li>
      <li>每个组合快捷键最多只能有一个主键。例如<code>&lt;press Ctrl+A&gt;</code>可以，<code>&lt;press Ctrl+A+B&gt;</code>不可以。</li>
    </ol>

    <h3>&lt;sleep&gt;相关</h3>
    <ol>
      <li><code>&lt;sleep 2s&gt;</code>可以写成<code>&lt;sleep 2&gt;</code>。</li>
      <li>sleep最小停顿时间是毫秒。例如<code>&lt;sleep 100ms&gt;</code>可以，<code>&lt;sleep 100.5ms&gt;</code>不可以。</li>
      <li><code>&lt;sleep 0.1005s&gt;</code>可以，此时它会四舍五入，相当于<code>&lt;sleep 0.101s&gt;</code>。</li>
      <li>如果停顿时间不符合规则，会原样输入。</li>
    </ol>

    <h3>&lt;img&gt;、&lt;file&gt;相关</h3>
    <p>图片、文件路径说明：</p>
    <ol>
      <li>只能写绝对路径。</li>
      <li>不能写文件夹路径。</li>
      <li>可以加引号。例如<code>&lt;img "C:\图片.png"&gt;</code>。</li>
      <li>如果路径不存在，会原样输入。</li>
      <li>在资源管理器里复制文件后，直接粘贴到正文框里会自动变成标签（图片变成<code>&lt;img&gt;</code>，其它文件变成<code>&lt;file&gt;</code>）。</li>
    </ol>
)";

QString helpPage(const char *body) {
    return QString("<html><head>%1</head><body>%2</body></html>").arg(QString::fromUtf8(kHelpStyle), QString::fromUtf8(body));
}

} // namespace

void showAdvancedInputHelp(QWidget *parent) {
    auto *window = new NoEscWidget(parent, Qt::Window);
    window->setStyleSheet(StyleSheets::kApp);
    window->setAttribute(Qt::WA_DeleteOnClose);
    window->setWindowTitle("如何更高级地输入？");
    window->setWindowIcon(parent->windowIcon());
    window->setObjectName("advancedInputHelp");
    const QScreen *screen = parent->screen();
    const QRect available = screen ? screen->availableGeometry() : QRect(0,0,900,700);
    window->resize(qMin(640,available.width()-32),qMin(620,available.height()-64));
    window->setMinimumSize(qMin(340,available.width()-32),qMin(280,available.height()-64));
    auto *layout = new QVBoxLayout(window);
    layout->setContentsMargins(12,12,12,12);

    auto *browser = new QTextBrowser(window);
    browser->setReadOnly(true);
    browser->setOpenLinks(false);
    layout->addWidget(browser,1);
    browser->setHtml(helpPage(kBasicTutorial));
    browser->setLineWrapMode(QTextEdit::WidgetWidth);
    browser->setWordWrapMode(QTextOption::WrapAtWordBoundaryOrAnywhere);
    QObject::connect(browser, &QTextBrowser::anchorClicked, window, [browser](const QUrl &url) {
        if (url == QUrl("lexkey://full-tutorial")) browser->setHtml(helpPage(kFullTutorial));
        else if (url == QUrl("lexkey://basic-tutorial")) browser->setHtml(helpPage(kBasicTutorial));
    });

    const QPoint desired=parent->frameGeometry().topLeft()+QPoint(30,30);
    window->move(qBound(available.left(),desired.x(),qMax(available.left(),available.right()-window->width())),
                 qBound(available.top(),desired.y(),qMax(available.top(),available.bottom()-window->height())));
    window->show();
    window->raise();
    window->activateWindow();
}
