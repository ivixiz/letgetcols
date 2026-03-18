#include <QApplication>
#include <QWidget>
#include <QVBoxLayout>
#include <QTableWidget>
#include <QHeaderView>
#include <QClipboard>
#include <QGuiApplication>
#include <QTableWidgetItem>
#include <QMouseEvent>
#include <QKeyEvent>
#include <QPushButton>
#include <QRandomGenerator>
#include <QSignalBlocker>
#include <QTimer>
#include <QPointer>
#include <QItemSelectionModel>
#include <QModelIndex>
#include <QLineEdit>
#include <QStyledItemDelegate>
#include <QCheckBox>
// (оставляем те же includes)
class AppendDelegate : public QStyledItemDelegate {
public:
    explicit AppendDelegate(QObject *parent = nullptr)
        : QStyledItemDelegate(parent) {}

    bool autoSelect = false; // 👈 ВОТ ОНО

    QWidget *createEditor(QWidget *parent,
                          const QStyleOptionViewItem &,
                          const QModelIndex &index) const override
    {
        QLineEdit *editor = new QLineEdit(parent);
        QString oldText = index.data(Qt::DisplayRole).toString();

        QTimer::singleShot(0, editor, [this, editor, oldText]() {
            editor->setText(oldText);

            if (autoSelect) {
                // 🔥 режим "выделить всё"
                editor->selectAll();
            } else {
                // 🔥 режим "дописать"
                editor->setCursorPosition(oldText.length());
                editor->deselect();
            }
        });

        return editor;
    }

    void setModelData(QWidget *editor,
                      QAbstractItemModel *model,
                      const QModelIndex &index) const override
    {
        QLineEdit *lineEdit = qobject_cast<QLineEdit*>(editor);
        if (!lineEdit) return;

        model->setData(index, lineEdit->text());
    }
};
class TableWidget : public QTableWidget {
    Q_OBJECT
public:
    TableWidget(int /*rows*/, int cols, QWidget *parent = nullptr)
        : QTableWidget(0, cols, parent)
    {
        delegate = new AppendDelegate(this);
        setItemDelegate(delegate);
        setHorizontalHeaderLabels({ "Column 1", "Column 2" });
        horizontalHeader()->setStretchLastSection(true);
        setSelectionMode(QAbstractItemView::ExtendedSelection);
        setSelectionBehavior(QAbstractItemView::SelectItems);

        insertPlusRow();

        connect(this, &QTableWidget::currentCellChanged,
                this, &TableWidget::onCurrentCellChanged);
        connect(this, &QTableWidget::itemChanged,
                this, &TableWidget::onItemChanged);
        connect(selectionModel(), &QItemSelectionModel::selectionChanged,
                this, &TableWidget::onSelectionChanged);
    }
    void activatePlusRow(int col = 0, bool startEditing = true) {
        const int row = rowCount() - 1;
        if (row < 0) return;

        QSignalBlocker blocker(this);
        QTableWidgetItem* plusItem = item(row, 0);
        if (!plusItem) return;

        plusItem->setFlags(Qt::ItemIsSelectable | Qt::ItemIsEnabled | Qt::ItemIsEditable);
        plusItem->setText("");
        const int cols = columnCount();
        for (int c = 1; c < cols; ++c) {
            auto it = item(row, c);
            if (!it) {
                it = new QTableWidgetItem("");
                setItem(row, c, it);
            }
            it->setFlags(Qt::ItemIsSelectable | Qt::ItemIsEnabled | Qt::ItemIsEditable);
        }

        insertPlusRow();

        setCurrentCell(row, col);
        scrollToItem(item(row, col), QAbstractItemView::PositionAtBottom);

        if (startEditing) {
            QPointer<TableWidget> safeThis(this);
            QTimer::singleShot(0, this, [safeThis, row, col]() {
                if (!safeThis) return;
                if (auto* it = safeThis->item(row, col))
                    safeThis->editItem(it);
            });
        }
    }
    void setAutoSelect(bool enabled) {
        if (delegate)
            delegate->autoSelect = enabled;
    }
    void setShiftToNext(bool enabled) {
        shiftToNext = enabled;
    }
private slots:
    void onSelectionChanged(const QItemSelection &selected, const QItemSelection &deselected) {
        qDebug() << "On selection changed";
        // добавляем новые выбранные элементы в конец вектора (QPersistentModelIndex — стабильный)
        selectionOrder.reserve(selectionOrder.size() + selected.indexes().size());
        for (const QModelIndex &idx : selected.indexes()) {
            QPersistentModelIndex p(idx);
            if (!selectionOrder.contains(p)) selectionOrder.append(p);
        }
        // удаляем отменённые
        for (const QModelIndex &idx : deselected.indexes()) {
            QPersistentModelIndex p(idx);
            selectionOrder.removeAll(p);
        }
    }
    void onCurrentCellChanged(int currentRow, int currentColumn,int previousRow, int previousColumn) {
        Q_UNUSED(currentColumn);
        Q_UNUSED(currentRow);
        qDebug() << "On current cell changed";
        if (previousRow < 0) return;
        const int totalRows = rowCount();
        if (previousRow == totalRows - 1) return;

        const int cols = columnCount();
        bool empty = true;
        for (int c = 0; c < cols; ++c) {
            if (auto *it = item(previousRow, c)) {
                if (!it->text().isEmpty()) { empty = false; break; }
            }
        }

        if (empty && totalRows > 2) { // плюс-строка + хотя бы 1 редактируемая
            QSignalBlocker blocker(this);
            setUpdatesEnabled(false);
            removeRow(previousRow);
            const int rc = rowCount();
            if (rc == 0) { insertPlusRow(); setUpdatesEnabled(true); return; }
            auto *it = item(rc - 1, 0);
            if (!it || it->text() != "+") insertPlusRow();
            setUpdatesEnabled(true);
        }
    }
    void onItemChanged(QTableWidgetItem *changedItem) {
        if (!changedItem) return;
        const int row = changedItem->row();
        const int col = changedItem->column();
        const int lastRow = rowCount() - 1;

        if (row == lastRow) return; // плюс-строка

        QSignalBlocker blocker(this);
        setUpdatesEnabled(false);

        QString newText = changedItem->text();
        
        // --- проверка на формулу =val++ / =val-- ---
        static const QRegularExpression incRx(R"(^=(\d+)\+\+$)");
        static const QRegularExpression decRx(R"(^=(\d+)\-\-$)");
        QRegularExpressionMatch matchInc = incRx.match(newText);
        QRegularExpressionMatch matchDec = decRx.match(newText);
        if (matchInc.hasMatch() || matchDec.hasMatch()) {
            bool ok = false;
            int val = (matchInc.hasMatch() ? matchInc.captured(1) : matchDec.captured(1)).toInt(&ok);
            if (!ok) { setUpdatesEnabled(true); return; }

            bool increment = matchInc.hasMatch(); // true = ++, false = --

            // Применяем к сохранённому порядку выделения (QPersistentModelIndex)
            for (const QPersistentModelIndex &pidx : qAsConst(selectionOrder)) {
                if (!pidx.isValid()) continue;
                if (pidx.row() == lastRow) continue;
                QTableWidgetItem* it = ensureEditableItem(pidx.row(), pidx.column());
                it->setText(QString::number(val));
                if (increment) ++val; else --val;
            }
            setUpdatesEnabled(true);
            return; // формула обработана
        }

        // --- мультивыбор (оптимизировано) ---
        auto indexes = selectionModel()->selectedIndexes();
        if (indexes.size() > 1) {
            const QString changedText = changedItem->text();

            // Группируем индексы по строкам -> вектор колонок
            QMap<int, QVector<int>> rowsMap;
            for (const QModelIndex &idx : indexes) {
                int r = idx.row();
                int c = idx.column();
                if (r == lastRow) continue;
                if (r == row && c == col) continue; // пропускаем изменяемую
                rowsMap[r].append(c);
            }

            // Проходим по каждой строке, сортируем колонки и применяем текст
            for (auto it = rowsMap.begin(); it != rowsMap.end(); ++it) {
                auto &colsVec = it.value();
                std::sort(colsVec.begin(), colsVec.end());
                const int r = it.key();
                for (int c : colsVec) {
                    QTableWidgetItem* target = item(r, c);
                    if (!target) {
                        target = new QTableWidgetItem(changedText);
                        target->setFlags(Qt::ItemIsSelectable | Qt::ItemIsEnabled | Qt::ItemIsEditable);
                        setItem(r, c, target);
                    } else {
                        target->setText(changedText);
                    }
                }
            }
        }

        // Перехожу к следующей ячейке
        int nextRow = row; 
        int nextCol = col; 
        if (shiftToNext) {
            nextCol++;
            const int cols = columnCount(); 
            if (nextCol >= cols) { 
                nextCol = 0; 
                nextRow++; 
            }
        }

        // Если мы дошли до плюс-строки
        if (nextRow >= rowCount() - 1) {
            QPointer<TableWidget> safeThis(this);
            // используем QTimer::singleShot, но захватываем QPointer — как было
            QTimer::singleShot(0, this, [safeThis, nextCol]() {
                if (!safeThis) return;
                safeThis->activatePlusRow(0, false);

                int newRow = safeThis->rowCount() - 2;
                if (auto* it = safeThis->item(newRow, nextCol)) {
                    safeThis->setCurrentCell(newRow, nextCol);
                    QTimer::singleShot(0, safeThis, [safeThis, it]() {
                        if (!safeThis) return;
                        safeThis->editItem(it);
                    });
                }
            });
            setUpdatesEnabled(true);
            return;
        }

        // Переходим к следующей ячейке (не плюс-строка)
        QPointer<TableWidget> safeThis(this);
        QTimer::singleShot(0, this, [safeThis, nextRow, nextCol]() {
            if (!safeThis) return;
            safeThis->setCurrentCell(nextRow, nextCol);
            if (auto* it = safeThis->item(nextRow, nextCol))
                safeThis->editItem(it);
        });

        setUpdatesEnabled(true);
    }
protected:
    void keyPressEvent(QKeyEvent *event) override {
        if (event->matches(QKeySequence::Copy)) {
            copySelectedCellsToClipboard();
            return;
        }
        if (event->key() == Qt::Key_Delete) {
            // очищаем все выделенные ячейки кроме плюс-строки
            const int lastRow = rowCount() - 1;
            auto selected = selectionModel()->selectedIndexes();
            QSignalBlocker blocker(this);
            setUpdatesEnabled(false);
            for (const QModelIndex &idx : selected) {
                if (idx.row() == lastRow) continue; // плюс-строка
                if (auto *it = item(idx.row(), idx.column())) {
                    it->setText("");
                }
            }
            setUpdatesEnabled(true);
            return;
        }
        if (event->key() == Qt::Key_Down) {
            int r = currentRow();
        if (r == rowCount() - 2) { // последняя редактируемая строка
                activatePlusRow();
                return;
            }
        }

        QTableWidget::keyPressEvent(event);
    }
    void mousePressEvent(QMouseEvent *event) override {
        const QModelIndex idx = indexAt(event->pos());
        if (idx.isValid() && idx.row() == rowCount() - 1) {
            activatePlusRow();
            return;
        }
        QTableWidget::mousePressEvent(event);
    }
private:
    bool shiftToNext = true;
    AppendDelegate *delegate;
    QVector<QPersistentModelIndex> selectionOrder;     // хранит порядок выделения — используем QPersistentModelIndex для устойчивости к изменениям модели
    QTableWidgetItem* ensureEditableItem(int r, int c) {
        if (auto *it = item(r, c)) {
            it->setFlags(Qt::ItemIsSelectable | Qt::ItemIsEnabled | Qt::ItemIsEditable);
            return it;
        }
        auto *newIt = new QTableWidgetItem("");
        newIt->setFlags(Qt::ItemIsSelectable | Qt::ItemIsEnabled | Qt::ItemIsEditable);
        setItem(r, c, newIt);
        return newIt;
    }
    void insertPlusRow() {
        const int rc = rowCount();
        if (rc > 0) {
            if (auto* last0 = item(rc - 1, 0)) {
                if (last0->text() == "+") return;
            }
        }

        int row = rc;
        insertRow(row);

        // Плюс-ячейка (только отображается, не выбирается, не редактируется)
        QTableWidgetItem* plusItem = new QTableWidgetItem("+");
        plusItem->setFlags(Qt::ItemIsEnabled);
        plusItem->setTextAlignment(Qt::AlignCenter);
        setItem(row, 0, plusItem);

        const int cols = columnCount();
        for (int c = 1; c < cols; ++c) {
            QTableWidgetItem* it = new QTableWidgetItem("");
            it->setFlags(Qt::ItemIsEnabled);
            setItem(row, c, it);
        }
    }
    void copySelectedCellsToClipboard() {
        auto selected = selectedItems();
        if (selected.isEmpty()) return;

        // формируем карту "строка → [ячейки]"
        QMap<int, QVector<QTableWidgetItem*>> rowsMap;
        for (auto* item : selected) {
            if (!item) continue;
            int row = item->row();
            if (row == rowCount() - 1) continue; // пропускаем плюс-строку
            rowsMap[row].append(item);
        }

        QString suffix;
        const QString chars = "ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789";
        // небольшая micro-оптимизация генерации суффикса
        QRandomGenerator *rand = QRandomGenerator::global();
        for (int i = 0; i < 6; ++i) suffix += chars.at(rand->bounded(chars.size()));

        QString result = QString("#let data%1 = (\n").arg(suffix);
        QList<int> keys = rowsMap.keys();
        std::sort(keys.begin(), keys.end());
        for (int row : keys) {
            auto &itemsRow = rowsMap[row];
            // сортируем по колонкам
            std::sort(itemsRow.begin(), itemsRow.end(), [](QTableWidgetItem* a, QTableWidgetItem* b){
                return a->column() < b->column();
            });
            QStringList cols;
            cols.reserve(columnCount());
            for (auto* it : itemsRow) cols << (it ? it->text() : QString());
            while (cols.size() < columnCount()) cols << ""; // заполняем пустые колонки
            result += QString("  (%1),\n").arg(cols.join(", "));
        }
        result += ")";

        QClipboard *clipboard = QGuiApplication::clipboard();
        clipboard->setText(result);
    }
};

class MainWindow : public QWidget {
    Q_OBJECT
public:
    MainWindow() {
        auto *layout = new QVBoxLayout(this);
        table = new TableWidget(0, 2);
        table->TableWidget::activatePlusRow(0, true); 
        QPushButton *copyButton = new QPushButton("Copy");
        QCheckBox *autoSelectBox = new QCheckBox("AutoSelect");
        QCheckBox *wrapBox = new QCheckBox("Shift To Next");
        layout->addWidget(table);
        layout->addWidget(autoSelectBox);
        wrapBox->setChecked(true);
        layout->addWidget(wrapBox);

        connect(autoSelectBox, &QCheckBox::toggled, this, [this](bool checked){
            table->setAutoSelect(checked);
        });
        connect(wrapBox, &QCheckBox::toggled, this, [this](bool checked){
            table->setShiftToNext(checked);
        });
        setWindowTitle("Cols to data");
        resize(250, 400);
    }
private:
    TableWidget* table;
    static QString randomAlphaNum(int length) {
        static const QString chars = "ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789";
        QString result;
        result.reserve(length);
        for (int i = 0; i < length; ++i) {
            int idx = QRandomGenerator::global()->bounded(chars.size());
            result += chars[idx];
        }
        return result;
    }

    void copyToClipboard() {
        QString suffix = randomAlphaNum(6);
        QString result;
        result.reserve(table->rowCount() * 20);
        result += QString("#let data%1 = (\n").arg(suffix);
        const int rc = table->rowCount();
        const int last = rc - 1;
        for (int i = 0; i < rc; ++i) {
            if (i == last) break; // пропускаем плюс-строку
            QString col1 = table->item(i, 0) ? table->item(i, 0)->text() : QString();
            QString col2 = table->item(i, 1) ? table->item(i, 1)->text() : QString();
            if (!col1.isEmpty() || !col2.isEmpty()) {
                result += QString("  (%1, %2),\n").arg(col1, col2);
            }
        }
        result += ")";
        QGuiApplication::clipboard()->setText(result);
    }
};

#ifndef __INTELLISENSE__
#include "main.moc"
#endif

int main(int argc, char* argv[]) {
    QApplication app(argc, argv);

    MainWindow w;
    w.show();
    return app.exec();
}