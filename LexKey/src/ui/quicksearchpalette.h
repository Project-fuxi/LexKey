#pragma once

#include <QDialog>

class QLabel;
class QLineEdit;
class QListWidget;
class QFocusEvent;
class QPlainTextEdit;

class QuickSearchPalette : public QDialog {
    Q_OBJECT

  public:
    explicit QuickSearchPalette(QWidget *parent = nullptr);

    QLineEdit *searchEdit() const;
    QListWidget *results() const;
    void setPreview(const QString &group, const QString &body);
    void setHintText(const QString &text);
    void setResultCount(int count);
    void showCentered();

  signals:
    void activateRequested();
    void focusLost();

  protected:
    bool eventFilter(QObject *watched, QEvent *event) override;
    void focusOutEvent(QFocusEvent *event) override;

  private:
    void moveSelection(int direction);

    QLineEdit *search_ = nullptr;
    QListWidget *results_ = nullptr;
    QPlainTextEdit *preview_ = nullptr;
    QLabel *hint_ = nullptr;
    QLabel *dragBar_ = nullptr;
    QPoint dragOffset_;
    bool dragging_ = false;
};
