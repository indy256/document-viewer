#include "epubfixture.h"
#include "pdfview.h"
#include "window.h"
#include "viewerstyle.h"
#include <QtCore/private/qzipreader_p.h>
#include <QApplication>
#include <QFile>
#include <QPainter>
#include <QPdfWriter>
#include <QScrollBar>
#include <QTemporaryDir>
#include <QTest>
#include <QWheelEvent>
#include <QFontDatabase>
#include <QAction>
#include <QComboBox>
#include <QCryptographicHash>
#include <QDir>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QLineEdit>
#include <QSettings>
#include <QSpinBox>
#include <QStatusBar>
#include <QTabWidget>
#include <QMouseEvent>
#include <QWindow>
#include <QStyle>
#include <QStyleOptionSlider>
#include <QDesktopServices>
#include <fpdf_doc.h>
#include <fpdf_text.h>
#include <QClipboard>
#include <QContextMenuEvent>
#include <QMenu>
#include <QScopeGuard>
#ifdef Q_OS_WIN
#include <windows.h>
#endif

class UrlReceiver : public QObject {
    Q_OBJECT
public:
    QUrl received;
public slots:
    void open(const QUrl &url) { received = url; }
};

class ViewerTests : public QObject {
    Q_OBJECT
private slots:
    void initTestCase() {
        QApplication::setStyle(new ViewerStyle);
        FPDF_InitLibrary();
        QString fontPath = qEnvironmentVariable("DOCUMENT_VIEWER_TEST_FONT");
        if (fontPath.isEmpty()) {
#ifdef Q_OS_WIN
            fontPath = qEnvironmentVariable("WINDIR") + "/Fonts/arial.ttf";
#elif defined(Q_OS_MACOS)
            fontPath = "/System/Library/Fonts/Supplemental/Arial.ttf";
#else
            fontPath = "/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf";
#endif
        }
        const int fontId = QFontDatabase::addApplicationFont(fontPath);
        QVERIFY2(fontId >= 0, qPrintable("Could not load test font: " + fontPath));
        QApplication::setFont(QFont(QFontDatabase::applicationFontFamilies(fontId).first(), 10));
    }
    void cleanupTestCase() { FPDF_DestroyLibrary(); }
    void documentDragScrolling() {
        QTemporaryDir directory;
        const auto path = directory.filePath("drag.pdf");
        {
            QPdfWriter writer(path);
            QPainter painter(&writer);
            painter.fillRect(QRect(0, 0, 100, 100), Qt::red);
        }
        PdfView view;
        view.resize(700, 450);
        view.show();
        QString error;
        QVERIFY2(view.open(path, {}, &error), qPrintable(error));
        view.setZoom(1.0);
        QTest::qWait(20);
        auto bar = view.verticalScrollBar();
        QVERIFY(bar->maximum() > 200);
        bar->setValue(0);
        const QPoint start(view.viewport()->width() / 2, 250);
        QTest::mousePress(view.viewport(), Qt::LeftButton, Qt::NoModifier, start);
        QTest::mouseMove(view.viewport(), start - QPoint(0, 2));
        QCOMPARE(bar->value(), 0);
        QTest::mouseMove(view.viewport(), start + QPoint(30, -100));
        QCOMPARE(bar->value(), 100);
        QCOMPARE(view.horizontalScrollBar()->value(), 0);
        QCOMPARE(view.viewport()->cursor().shape(), Qt::ClosedHandCursor);
        QVERIFY(!view.hasSelection());
        QTest::mouseMove(view.viewport(), start - QPoint(0, 40));
        QCOMPARE(bar->value(), 40);
        QTest::mouseRelease(view.viewport(), Qt::LeftButton, Qt::NoModifier, start - QPoint(0, 40));
        QVERIFY(view.viewport()->cursor().shape() != Qt::ClosedHandCursor);
        QTest::mouseMove(view.viewport(), start);
        QCOMPARE(bar->value(), 40);

        // Background margins and right-button drags must not pan the document.
        for (const auto button : {Qt::LeftButton, Qt::RightButton}) {
            const QPoint origin = button == Qt::LeftButton ? QPoint(5, 250) : start;
            QTest::mousePress(view.viewport(), button, Qt::NoModifier, origin);
            QTest::mouseMove(view.viewport(), origin - QPoint(0, 80));
            QTest::mouseRelease(view.viewport(), button, Qt::NoModifier, origin - QPoint(0, 80));
            QCOMPARE(bar->value(), 40);
        }
        QTest::mousePress(view.viewport(), Qt::LeftButton, Qt::NoModifier, start);
        QTest::mouseMove(view.viewport(), start - QPoint(0, 80));
        QCOMPARE(bar->value(), 120);
        view.hide();
        view.show();
        QTest::mouseMove(view.viewport(), start);
        QCOMPARE(bar->value(), 120);
        QTest::mouseRelease(view.viewport(), Qt::LeftButton, Qt::NoModifier, start);
    }
    void textSelection_data() {
        QTest::addColumn<int>("rotation");
        for (int rotation : {0, 90, 180, 270})
            QTest::newRow(qPrintable(QString::number(rotation))) << rotation;
    }
    void textSelection() {
        QFETCH(int, rotation);
        QTemporaryDir directory;
        const auto path = directory.filePath("selection.pdf");
        const QByteArray first = "BT /F1 20 Tf 30 310 Td (Alpha beta) Tj 0 -40 Td (Gamma delta) Tj ET";
        const QByteArray second = "BT /F1 20 Tf 30 310 Td (Second page) Tj ET";
        const QByteArray page = "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 300 400] /CropBox [10 20 290 380] /Rotate "
            + QByteArray::number(rotation) + " /Resources << /Font << /F1 5 0 R >> >> /Contents ";
        const QList<QByteArray> objects = {
            "<< /Type /Catalog /Pages 2 0 R >>", "<< /Type /Pages /Kids [3 0 R 4 0 R] /Count 2 >>",
            page + "6 0 R >>", page + "7 0 R >>", "<< /Type /Font /Subtype /Type1 /BaseFont /Helvetica >>",
            "<< /Length " + QByteArray::number(first.size()) + " >>\nstream\n" + first + "\nendstream",
            "<< /Length " + QByteArray::number(second.size()) + " >>\nstream\n" + second + "\nendstream"
        };
        QByteArray pdf = "%PDF-1.7\n";
        QList<int> offsets{0};
        for (int i = 0; i < objects.size(); ++i) {
            offsets.append(pdf.size());
            pdf += QByteArray::number(i + 1) + " 0 obj\n" + objects[i] + "\nendobj\n";
        }
        const int xref = pdf.size();
        pdf += "xref\n0 " + QByteArray::number(offsets.size()) + "\n0000000000 65535 f \n";
        for (int i = 1; i < offsets.size(); ++i)
            pdf += QByteArray::number(offsets[i]).rightJustified(10, '0') + " 00000 n \n";
        pdf += "trailer\n<< /Size " + QByteArray::number(offsets.size()) + " /Root 1 0 R >>\nstartxref\n"
            + QByteArray::number(xref) + "\n%%EOF\n";
        QFile file(path);
        QVERIFY(file.open(QIODevice::WriteOnly));
        QCOMPARE(file.write(pdf), pdf.size());
        file.close();
        PdfView view;
        view.resize(700, 650);
        view.show();
        QString error;
        QVERIFY2(view.open(path, {}, &error), qPrintable(error));
        view.setZoom(1.25);
        view.goToPage(0);
        view.activateWindow();
        view.setFocus();
        QTRY_VERIFY(view.hasFocus());
        QTest::qWait(20);
        auto point = [&](int pageIndex, int character) {
            auto doc = FPDF_LoadMemDocument64(pdf.constData(), pdf.size(), nullptr);
            auto page = FPDF_LoadPage(doc, pageIndex);
            auto text = FPDFText_LoadPage(page);
            const QString phrase = pageIndex ? "Second page" : "Alpha beta";
            auto search = FPDFText_FindStart(text, phrase.utf16(), 0, 0);
            if (FPDFText_FindNext(search)) character += FPDFText_GetSchResultIndex(search);
            FPDFText_FindClose(search);
            double left, right, bottom, top;
            FPDFText_GetCharBox(text, character, &left, &right, &bottom, &top);
            const double width = FPDF_GetPageWidthF(page) * view.zoom();
            const double height = FPDF_GetPageHeightF(page) * view.zoom();
            const QRect rect = QRectF((std::max(double(view.viewport()->width()), width + 48) - width) / 2,
                24 + pageIndex * (height + 24), width, height).toAlignedRect();
            int x, y;
            FPDF_PageToDevice(page, rect.x(), rect.y(), rect.width(), rect.height(), 0,
                (left + right) / 2, (bottom + top) / 2, &x, &y);
            FPDFText_ClosePage(text);
            FPDF_ClosePage(page);
            FPDF_CloseDocument(doc);
            return QPoint(x - view.horizontalScrollBar()->value(), y - view.verticalScrollBar()->value());
        };
        auto drag = [&](const QPoint &start, const QPoint &end) {
            QTest::mousePress(view.viewport(), Qt::LeftButton, Qt::NoModifier, start);
            QTest::mouseMove(view.viewport(), end);
            QTest::mouseRelease(view.viewport(), Qt::LeftButton, Qt::NoModifier, end);
        };
        const auto before = view.viewport()->grab().toImage();
        drag(point(0, 0), point(0, 9));
        QCOMPARE(view.selectedText(), QString("Alpha beta"));
        QVERIFY(view.viewport()->grab().toImage() != before);
        QApplication::clipboard()->setText("old clipboard");
        QTest::keySequence(&view, QKeySequence::Copy);
        QCOMPARE(QApplication::clipboard()->text(), QString("Alpha beta"));
        drag(point(0, 9), point(0, 0));
        QCOMPARE(view.selectedText(), QString("Alpha beta"));
        QTest::mouseDClick(view.viewport(), Qt::LeftButton, Qt::NoModifier, point(0, 7));
        QCOMPARE(view.selectedText(), QString("beta"));
        view.setZoom(1.5);
        QCOMPARE(view.selectedText(), QString("beta"));
        QVERIFY(!view.open(directory.filePath("missing.pdf"), {}, &error));
        QCOMPARE(view.selectedText(), QString("beta"));
        QTest::mouseClick(view.viewport(), Qt::LeftButton, Qt::NoModifier, QPoint(5, 5));
        QVERIFY(!view.hasSelection());
        QTest::keySequence(&view, QKeySequence::Copy);
        QCOMPARE(QApplication::clipboard()->text(), QString("Alpha beta"));
        if (rotation == 0) {
            view.goToPage(0);
            QTest::mousePress(view.viewport(), Qt::LeftButton, Qt::NoModifier, point(0, 0));
            view.goToPage(1);
            QTest::mouseMove(view.viewport(), point(1, 10));
            QTest::mouseRelease(view.viewport(), Qt::LeftButton, Qt::NoModifier, point(1, 10));
            QCOMPARE(view.selectedText().simplified(), QString("Alpha beta Gamma delta Second page"));
        }
        QVERIFY(view.open(path, {}, &error));
        QVERIFY(!view.hasSelection());
        view.setZoom(1.25);
        view.goToPage(0);
        QTest::mousePress(view.viewport(), Qt::LeftButton, Qt::NoModifier, point(0, 0));
        const QPoint edge(view.viewport()->width() / 2, view.viewport()->height() - 1);
        QTest::mouseMove(view.viewport(), edge);
        const auto scrollBefore = view.verticalScrollBar()->value();
        QTRY_VERIFY(view.verticalScrollBar()->value() > scrollBefore);
        QTest::mouseRelease(view.viewport(), Qt::LeftButton, Qt::NoModifier, edge);
        const auto scrollAfter = view.verticalScrollBar()->value();
        QTest::qWait(100);
        QCOMPARE(view.verticalScrollBar()->value(), scrollAfter);
    }
    void copyFormats_data() {
        QTest::addColumn<bool>("epub");
        QTest::newRow("PDF Unicode") << false;
        QTest::newRow("EPUB link text") << true;
    }
    void copyFormats() {
        QFETCH(bool, epub);
        QTemporaryDir directory;
        const auto path = directory.filePath(epub ? "copy book.epub" : "copy book.pdf");
        const QString expected = epub ? QString("Next chapter") : QString::fromUtf8("caf\xc3\xa9 \xd0\x9f\xd1\x80\xd0\xb8\xd0\xb2\xd0\xb5\xd1\x82");
        QByteArray pdf;
        QString error;
        if (epub) {
            makeBook(path, false, "3.0");
            QZipReader archive(path);
            pdf = renderEpub(archive, &error);
        } else {
            {
                QPdfWriter writer(path);
                writer.setResolution(72);
                QPainter painter(&writer);
                painter.setFont(QFont(QApplication::font().family(), 20));
                painter.drawText(50, 100, expected);
            }
            QFile file(path);
            QVERIFY(file.open(QIODevice::ReadOnly));
            pdf = file.readAll();
        }
        Window window;
        window.show();
        QVERIFY(window.openDocument(path));
        auto view = qobject_cast<PdfView *>(window.findChild<QTabWidget *>()->currentWidget());
        window.activateWindow();
        view->setFocus();
        QTRY_VERIFY(view->hasFocus());
        QTest::qWait(20);
        auto doc = FPDF_LoadMemDocument64(pdf.constData(), pdf.size(), nullptr);
        QVERIFY(doc);
        auto page = FPDF_LoadPage(doc, 0);
        auto text = FPDFText_LoadPage(page);
        auto search = FPDFText_FindStart(text, expected.utf16(), 0, 0);
        QVERIFY(FPDFText_FindNext(search));
        const int start = FPDFText_GetSchResultIndex(search);
        const int end = start + FPDFText_GetSchCount(search) - 1;
        auto position = [&](int character) {
            double left, right, bottom, top;
            FPDFText_GetCharBox(text, character, &left, &right, &bottom, &top);
            const double width = FPDF_GetPageWidthF(page) * view->zoom();
            const double height = FPDF_GetPageHeightF(page) * view->zoom();
            const QRect rect = QRectF((view->viewport()->width() - width) / 2, 24, width, height).toAlignedRect();
            int x, y;
            FPDF_PageToDevice(page, rect.x(), rect.y(), rect.width(), rect.height(), 0,
                (left + right) / 2, (bottom + top) / 2, &x, &y);
            return QPoint(x, y);
        };
        const auto first = position(start), last = position(end);
        FPDFText_FindClose(search);
        FPDFText_ClosePage(text);
        FPDF_ClosePage(page);
        FPDF_CloseDocument(doc);
        auto copyFromMenu = [&](int index, const QString &label) {
            QApplication::clipboard()->setText("old clipboard");
            QTimer::singleShot(0, &window, [view, index, label] {
                auto menu = qobject_cast<QMenu *>(QApplication::activePopupWidget());
                QVERIFY(menu);
                const auto closeMenu = qScopeGuard([menu] { menu->close(); });
                QCOMPARE(menu->actions().first()->isEnabled(), view->hasSelection());
                const auto action = menu->actions().value(index);
                QVERIFY(action);
                QCOMPARE(action->text(), label);
                QVERIFY(action->isEnabled());
                menu->setActiveAction(action);
                QTest::keyClick(menu, Qt::Key_Return);
            });
            QContextMenuEvent context(QContextMenuEvent::Mouse, first, view->viewport()->mapToGlobal(first));
            QApplication::sendEvent(view->viewport(), &context);
        };
        copyFromMenu(1, "Copy document path");
        QCOMPARE(QApplication::clipboard()->text(), QDir::toNativeSeparators(path));
        QTest::mousePress(view->viewport(), Qt::LeftButton, Qt::NoModifier, first);
        QTest::mouseMove(view->viewport(), last);
        QTest::mouseRelease(view->viewport(), Qt::LeftButton, Qt::NoModifier, last);
        QCOMPARE(view->selectedText(), expected);
        QCOMPARE(view->currentPage(), 0); // Dragging linked text must not follow its link.
        copyFromMenu(0, "Copy");
        QCOMPARE(QApplication::clipboard()->text(), expected);
        // Document Copy must not consume shortcuts from editable toolbar fields.
        const auto field = window.findChild<QComboBox *>()->lineEdit();
        QVERIFY(field);
        field->setText("75%");
        field->setFocus();
        field->selectAll();
        QTest::keySequence(field, QKeySequence::Copy);
        QCOMPARE(QApplication::clipboard()->text(), QString("75%"));
    }
    void navigationHistory() {
        QTemporaryDir directory;
        const auto path = directory.filePath("history.pdf");
        {
            QPdfWriter writer(path);
            QPainter painter(&writer);
            for (int i = 0; i < 4; ++i) {
                if (i) writer.newPage();
                painter.drawText(50, 100, "History test");
            }
        }
        Window window;
        window.show();
        QTest::mouseClick(&window, Qt::BackButton);
        QVERIFY(window.openDocument(path));
        QCoreApplication::processEvents();
        auto tabs = window.findChild<QTabWidget *>();
        auto view = qobject_cast<PdfView *>(tabs->currentWidget());
        QVERIFY(view);
        view->setZoom(1.0);
        view->goBack();
        view->goForward();
        QCOMPARE(view->currentPage(), 0);
        view->verticalScrollBar()->setValue(123);
        view->goToPage(3);
        QTest::keyClick(view, Qt::Key_Left, Qt::AltModifier);
        QCOMPARE(view->verticalScrollBar()->value(), 123);
        QTest::keyClick(view, Qt::Key_Forward);
        QCOMPARE(view->currentPage(), 3);
        QTest::mouseClick(view->verticalScrollBar(), Qt::BackButton);
        QCOMPARE(view->verticalScrollBar()->value(), 123);
        view->goToPage(1); // A new jump discards the forward branch.
        view->goForward();
        QCOMPARE(view->currentPage(), 1);
        view->goToPage(1); // A no-op must not add a history entry.
        view->goBack();
        QCOMPARE(view->verticalScrollBar()->value(), 123);
        const auto secondPath = directory.filePath("second.pdf");
        QVERIFY(QFile::copy(path, secondPath));
        QVERIFY(window.openDocument(secondPath));
        auto second = qobject_cast<PdfView *>(tabs->currentWidget());
        QVERIFY(second && second != view);
        QTest::keyClick(second, Qt::Key_Forward);
        QCOMPARE(second->currentPage(), 0);
        tabs->setCurrentWidget(view);
        QTest::keyClick(view, Qt::Key_Right, Qt::AltModifier);
        QCOMPARE(view->currentPage(), 1);
        QString error;
        QVERIFY(!view->open(directory.filePath("missing.pdf"), {}, &error));
        view->goBack();
        QCOMPARE(view->verticalScrollBar()->value(), 123);
        QVERIFY(view->open(path, {}, &error));
        view->goForward();
        view->goBack();
        QCOMPARE(view->verticalScrollBar()->value(), 0);
    }
    void pdfLinks_data() {
        QTest::addColumn<int>("rotation");
        QTest::newRow("normal") << 0;
        QTest::newRow("rotated") << 90;
    }
    void pdfLinks() {
        QFETCH(int, rotation);
        QTemporaryDir directory;
        const auto path = directory.filePath("links.pdf");
        QList<QByteArray> objects = {
            "<< /Type /Catalog /Pages 2 0 R /Names << /Dests << /Names [(chapter) [5 0 R /XYZ 100 500 1.5]] >> >> >>",
            "<< /Type /Pages /Kids [3 0 R 4 0 R 5 0 R] /Count 3 >>",
            "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 600 800] /Rotate " + QByteArray::number(rotation)
                + " /Annots [6 0 R 7 0 R 8 0 R 9 0 R] >>",
            "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 600 800] >>",
            "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 600 800] >>",
            "<< /Type /Annot /Subtype /Link /Rect [50 700 200 740] /Dest [4 0 R /Fit] >>",
            "<< /Type /Annot /Subtype /Link /Rect [50 600 200 640] /A << /S /GoTo /D (chapter) >> >>",
            "<< /Type /Annot /Subtype /Link /Rect [50 500 200 540] /A << /S /URI /URI (https://example.com/read?q=1#part) >> >>",
            "<< /Type /Annot /Subtype /Link /Rect [50 400 200 440] /A << /S /URI /URI (javascript:blocked) >> >>"
        };
        QByteArray pdf = "%PDF-1.7\n";
        QList<int> offsets{0};
        for (int i = 0; i < objects.size(); ++i) {
            offsets.append(pdf.size());
            pdf += QByteArray::number(i + 1) + " 0 obj\n" + objects[i] + "\nendobj\n";
        }
        const int xref = pdf.size();
        pdf += "xref\n0 " + QByteArray::number(offsets.size()) + "\n0000000000 65535 f \n";
        for (int i = 1; i < offsets.size(); ++i)
            pdf += QByteArray::number(offsets[i]).rightJustified(10, '0') + " 00000 n \n";
        pdf += "trailer\n<< /Size " + QByteArray::number(offsets.size()) + " /Root 1 0 R >>\nstartxref\n"
            + QByteArray::number(xref) + "\n%%EOF\n";
        QFile file(path);
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.write(pdf);
        file.close();
        PdfView view;
        view.resize(640, 500);
        view.show();
        QString error;
        QVERIFY2(view.open(path, {}, &error), qPrintable(error));
        view.setZoom(1.2);
        auto point = [&](double y) {
            auto doc = FPDF_LoadMemDocument64(pdf.constData(), pdf.size(), nullptr);
            auto page = FPDF_LoadPage(doc, 0);
            const int width = qCeil(FPDF_GetPageWidthF(page) * view.zoom());
            const int height = qCeil(FPDF_GetPageHeightF(page) * view.zoom());
            int x = 0, py = 0;
            FPDF_PageToDevice(page, 24, 24, width, height, 0, 120, y, &x, &py);
            FPDF_ClosePage(page);
            FPDF_CloseDocument(doc);
            view.horizontalScrollBar()->setValue(std::max(0, x - 200));
            view.verticalScrollBar()->setValue(std::max(0, py - 200));
            return QPoint(x - view.horizontalScrollBar()->value(), py - view.verticalScrollBar()->value());
        };
        auto first = point(720);
        QTest::mouseMove(view.viewport(), first);
        QCOMPARE(view.viewport()->cursor().shape(), Qt::PointingHandCursor);
        const auto before = view.verticalScrollBar()->value();
        const auto beforeX = view.horizontalScrollBar()->value();
        QTest::mouseClick(view.viewport(), Qt::RightButton, Qt::NoModifier, first);
        QCOMPARE(view.verticalScrollBar()->value(), before);
        QTest::mousePress(view.viewport(), Qt::LeftButton, Qt::NoModifier, first);
        QTest::mouseMove(view.viewport(), first + QPoint(30, 0));
        QTest::mouseRelease(view.viewport(), Qt::LeftButton, Qt::NoModifier, first + QPoint(30, 0));
        QCOMPARE(view.verticalScrollBar()->value(), before);
        QTest::mouseClick(view.viewport(), Qt::LeftButton, Qt::NoModifier, first);
        QCOMPARE(view.currentPage(), 1);
        const auto destination = view.verticalScrollBar()->value();
        QTest::mouseClick(view.viewport(), Qt::BackButton);
        QCOMPARE(view.verticalScrollBar()->value(), before);
        QCOMPARE(view.horizontalScrollBar()->value(), beforeX);
        QTest::mouseClick(view.viewport(), Qt::ForwardButton);
        QCOMPARE(view.verticalScrollBar()->value(), destination);
        const auto secondLink = point(620);
        const auto secondOrigin = view.verticalScrollBar()->value();
        const auto secondOriginX = view.horizontalScrollBar()->value();
        QTest::mouseClick(view.viewport(), Qt::LeftButton, Qt::NoModifier, secondLink);
        QCOMPARE(view.currentPage(), 2);
        QCOMPARE(view.zoom(), 1.5);
        view.verticalScrollBar()->setValue(view.verticalScrollBar()->value() + 40);
        const auto secondDestination = view.verticalScrollBar()->value();
        QTest::mouseClick(view.viewport(), Qt::BackButton);
        QCOMPARE(view.zoom(), 1.2);
        QCOMPARE(view.verticalScrollBar()->value(), secondOrigin);
        QCOMPARE(view.horizontalScrollBar()->value(), secondOriginX);
        QTest::mouseClick(view.viewport(), Qt::ForwardButton);
        QCOMPARE(view.zoom(), 1.5);
        QCOMPARE(view.verticalScrollBar()->value(), secondDestination);
        view.setZoom(1.2);
        UrlReceiver receiver;
        QDesktopServices::setUrlHandler("https", &receiver, "open");
        QTest::mouseClick(view.viewport(), Qt::LeftButton, Qt::NoModifier, point(520));
        QDesktopServices::unsetUrlHandler("https");
        QCOMPARE(receiver.received, QUrl("https://example.com/read?q=1#part"));
        QTest::mouseMove(view.viewport(), point(420));
        QCOMPARE(view.viewport()->cursor().shape(), Qt::ArrowCursor);
    }
    void plainTextLinks_data() {
        QTest::addColumn<QString>("printed");
        QTest::addColumn<QUrl>("expected");
        QTest::newRow("https") << QString("https://example.com/read?q=1#part") << QUrl("https://example.com/read?q=1#part");
        QTest::newRow("http") << QString("http://example.com/read") << QUrl("http://example.com/read");
        QTest::newRow("www") << QString("www.example.com/read") << QUrl("http://www.example.com/read");
        QTest::newRow("email") << QString("reader@example.com") << QUrl("mailto:reader@example.com");
    }
    void plainTextLinks() {
        QFETCH(QString, printed);
        QFETCH(QUrl, expected);
        QTemporaryDir directory;
        const auto path = directory.filePath("plain-link.pdf");
        {
            QPdfWriter writer(path);
            writer.setResolution(72);
            QPainter painter(&writer);
            painter.setFont(QFont(QApplication::font().family(), 14));
            painter.drawText(40, 250, "See (" + printed + ").");
        }
        QFile file(path);
        QVERIFY(file.open(QIODevice::ReadOnly));
        const auto pdf = file.readAll();
        auto doc = FPDF_LoadMemDocument64(pdf.constData(), pdf.size(), nullptr);
        QVERIFY(doc);
        const auto closeDoc = qScopeGuard([&] { FPDF_CloseDocument(doc); });
        auto page = FPDF_LoadPage(doc, 0);
        QVERIFY(page);
        const auto closePage = qScopeGuard([&] { FPDF_ClosePage(page); });
        auto text = FPDFText_LoadPage(page);
        QVERIFY(text);
        const auto closeText = qScopeGuard([&] { FPDFText_ClosePage(text); });
        auto search = FPDFText_FindStart(text, printed.utf16(), 0, 0);
        QVERIFY(search);
        const auto closeSearch = qScopeGuard([&] { FPDFText_FindClose(search); });
        QVERIFY(FPDFText_FindNext(search));
        const int start = FPDFText_GetSchResultIndex(search);
        const int end = start + FPDFText_GetSchCount(search) - 1;
        PdfView view;
        view.resize(800, 600);
        view.show();
        QString error;
        QVERIFY2(view.open(path, {}, &error), qPrintable(error));
        QTest::qWait(20);
        UrlReceiver receiver;
        QDesktopServices::setUrlHandler(expected.scheme(), &receiver, "open");
        const auto resetHandler = qScopeGuard([&] { QDesktopServices::unsetUrlHandler(expected.scheme()); });
        for (double zoom : {0.8, 1.5}) {
            view.setZoom(zoom);
            view.horizontalScrollBar()->setValue(30);
            view.verticalScrollBar()->setValue(80);
            auto position = [&](int character) {
                double left, right, bottom, top;
                FPDFText_GetCharBox(text, character, &left, &right, &bottom, &top);
                const double width = FPDF_GetPageWidthF(page) * zoom;
                const double height = FPDF_GetPageHeightF(page) * zoom;
                const QRect rect = QRectF((std::max(double(view.viewport()->width()), width + 48) - width) / 2,
                    24, width, height).toAlignedRect();
                int x, y;
                FPDF_PageToDevice(page, rect.x(), rect.y(), rect.width(), rect.height(), 0,
                    (left + right) / 2, (bottom + top) / 2, &x, &y);
                return QPoint(x - view.horizontalScrollBar()->value(), y - view.verticalScrollBar()->value());
            };
            const auto first = position(start), last = position(end);
            QTest::mouseMove(view.viewport(), first);
            QCOMPARE(view.viewport()->cursor().shape(), Qt::PointingHandCursor);
            receiver.received = QUrl();
            QTest::mouseClick(view.viewport(), Qt::LeftButton, Qt::NoModifier, first);
            QCOMPARE(receiver.received, expected);
            receiver.received = QUrl();
            QTest::mouseClick(view.viewport(), Qt::RightButton, Qt::NoModifier, first);
            QVERIFY(receiver.received.isEmpty());
            QTest::mousePress(view.viewport(), Qt::LeftButton, Qt::NoModifier, first);
            QTest::mouseMove(view.viewport(), last);
            QTest::mouseRelease(view.viewport(), Qt::LeftButton, Qt::NoModifier, last);
            QVERIFY(receiver.received.isEmpty());
            QCOMPARE(view.selectedText(), printed);
        }
    }
    void epubLinks() {
        QTemporaryDir directory;
        const auto path = directory.filePath("links.epub");
        makeBook(path, false, "3.0");
        PdfView view;
        view.resize(700, 600);
        view.show();
        QString error;
        QVERIFY2(view.open(path, {}, &error), qPrintable(error));
        // Search centers the link text, letting clicks exercise the rendered annotation.
        view.search("Next chapter");
        QTRY_VERIFY(!view.isSearching());
        QCOMPARE(view.matchCount(), 1);
        bool clicked = false;
        for (int y = 0; y < view.viewport()->height() && !clicked; y += 2) {
            for (int x = 0; x < view.viewport()->width() && !clicked; x += 4) {
                QTest::mouseMove(view.viewport(), QPoint(x, y), 0);
                if (view.viewport()->cursor().shape() == Qt::PointingHandCursor) {
                    const int origin = view.verticalScrollBar()->value();
                    QTest::mouseClick(view.viewport(), Qt::LeftButton, Qt::NoModifier, QPoint(x, y));
                    const int destination = view.verticalScrollBar()->value();
                    QTest::mouseClick(view.viewport(), Qt::BackButton);
                    QCOMPARE(view.verticalScrollBar()->value(), origin);
                    QCOMPARE(view.fitMode(), PdfView::Fit::Custom);
                    QTest::mouseClick(view.viewport(), Qt::ForwardButton);
                    QCOMPARE(view.verticalScrollBar()->value(), destination);
                    clicked = true;
                }
            }
        }
        QVERIFY(clicked);
        QCOMPARE(view.currentPage(), 1);
    }
    void epubReading() {
        QTemporaryDir directory;
        const auto epubPath = directory.filePath(QString::fromUtf8("book-é.epub"));
        makeBook(epubPath, false, "3.0");
        const auto sessionPath = directory.filePath("session.json");
        {
            Window window(sessionPath);
            window.show();
            QTest::qWait(20);
            QVERIFY(window.openDocument(epubPath));
            auto view = qobject_cast<PdfView *>(window.findChild<QTabWidget *>()->currentWidget());
            QCOMPARE(view->pageCount(), 2);
            const auto image = view->viewport()->grab().toImage();
            bool hasRed = false, hasBlue = false;
            for (int y = 0; y < image.height(); ++y) {
                for (int x = 0; x < image.width(); ++x) {
                    const auto color = image.pixelColor(x, y);
                    hasRed |= color.red() > 220 && color.green() < 40 && color.blue() < 40;
                    hasBlue |= color.blue() > 180 && color.red() < 80 && color.green() < 80;
                }
            }
            QVERIFY(hasRed); // Archive image paths and percent decoding.
            QVERIFY(hasBlue); // Linked stylesheet applied.
            view->search("needle");
            QTRY_VERIFY(!view->isSearching());
            QCOMPARE(view->matchCount(), 2);
            QCOMPARE(view->currentPage(), 0);
            view->nextMatch();
            QCOMPARE(view->currentPage(), 1); // Spine order, not manifest/archive order.
            view->setZoom(1.8);
            view->verticalScrollBar()->setValue(1100);
            window.close();
        }
        {
            Window window(sessionPath);
            window.show();
            QTest::qWait(100);
            auto view = qobject_cast<PdfView *>(window.findChild<QTabWidget *>()->currentWidget());
            QCOMPARE(view->pageCount(), 2);
            QCOMPARE(view->zoom(), 1.8);
            QCOMPARE(view->verticalScrollBar()->value(), 1100);
            const auto broken = directory.filePath("broken.epub");
            makeBook(broken, true, "3.0");
            QString error;
            QVERIFY(!view->open(broken, {}, &error));
            QVERIFY(error.contains("missing"));
            QCOMPARE(view->pageCount(), 2); // Failure keeps the current book open.
            const auto epub2 = directory.filePath("older.epub");
            makeBook(epub2, false, "2.0");
            QVERIFY(view->open(epub2, {}, &error));
            QCOMPARE(view->pageCount(), 2);
        }
    }
    void substringSearch() {
        QTemporaryDir directory;
        const auto path = directory.filePath("search.pdf");
        {
            QPdfWriter writer(path);
            writer.setResolution(72);
            QPainter painter(&writer);
            painter.setFont(QFont("Arial", 18));
            painter.drawText(50, 100, "Alpha alphabet ALPHA");
            writer.newPage();
            painter.drawText(50, 100, "Another alpha and banana");
        }
        Window window;
        window.show();
        window.activateWindow();
        QVERIFY(QTest::qWaitForWindowActive(&window));
        QVERIFY(window.openDocument(path));
        auto tabs = window.findChild<QTabWidget *>();
        auto view = qobject_cast<PdfView *>(tabs->currentWidget());
        QTest::keyClick(view, Qt::Key_F, Qt::ControlModifier);
        auto field = window.findChild<QLineEdit *>("documentSearch");
        QVERIFY(field->isVisible());
        bool navigatedWhileSearching = false;
        int partialScrollPosition = -1;
        const auto partialSearch = connect(view, &PdfView::searchChanged, &window, [&] {
            if (navigatedWhileSearching || !view->isSearching() || view->matchCount() < 2) return;
            navigatedWhileSearching = true; // Navigation emits searchChanged again.
            QCOMPARE(view->currentMatch(), 0);
            for (auto action : window.findChildren<QAction *>())
                if (action->text() == "Next" || action->text() == "Previous") QVERIFY(action->isEnabled());
            QTest::keyClick(field, Qt::Key_F3);
            QCOMPARE(view->currentMatch(), 1);
            partialScrollPosition = view->verticalScrollBar()->value();
        });
        QTest::keyClicks(field, "alpha");
        QTRY_VERIFY(!view->isSearching());
        disconnect(partialSearch);
        QVERIFY(navigatedWhileSearching);
        QCOMPARE(view->currentMatch(), 1); // Completion must preserve the user's selection and position.
        QCOMPARE(view->verticalScrollBar()->value(), partialScrollPosition);
        view->nextMatch(-1);
        QCOMPARE(view->matchCount(), 4); // Includes alphabet and different letter cases.
        QCOMPARE(view->currentMatch(), 0);
        QTest::keyClick(field, Qt::Key_Return);
        QCOMPARE(view->currentMatch(), 1);
        view->nextMatch();
        view->nextMatch();
        QCOMPARE(view->currentMatch(), 3);
        QCOMPARE(view->currentPage(), 1);
        view->nextMatch();
        QCOMPARE(view->currentMatch(), 0);
        view->nextMatch(-1);
        QCOMPARE(view->currentMatch(), 3);
        view->search("ana");
        QTRY_VERIFY(!view->isSearching());
        QCOMPARE(view->matchCount(), 2); // Overlapping substrings in banana.
        auto highlighted = view->viewport()->grab().toImage();
        view->search("");
        QVERIFY(!view->isSearching());
        QCOMPARE(view->matchCount(), 0);
        QVERIFY(highlighted != view->viewport()->grab().toImage());
        view->search("missing phrase");
        QTRY_VERIFY(!view->isSearching());
        QCOMPARE(view->matchCount(), 0);
        view->search("alpha");
        view->search("banana"); // Cancel an obsolete query before its first page is scanned.
        QTRY_VERIFY(!view->isSearching());
        QCOMPARE(view->matchCount(), 1);
        const auto otherPath = directory.filePath("other.pdf");
        QVERIFY(QFile::copy(path, otherPath));
        QVERIFY(window.openDocument(otherPath));
        auto other = qobject_cast<PdfView *>(tabs->currentWidget());
        QVERIFY(other->searchText().isEmpty());
        other->search("another");
        QTRY_VERIFY(!other->isSearching());
        tabs->setCurrentIndex(0);
        QCOMPARE(field->text(), QString("banana"));
        QCOMPARE(view->matchCount(), 1);
        QCOMPARE(other->searchText(), QString("another"));
    }
    void documentReadingProgress() {
        QTemporaryDir directory;
        const auto sessionPath = directory.filePath("session.json");
        const auto readStatusPath = directory.filePath("read-status.ini");
        const auto path = directory.filePath("book.pdf");
        const auto copy = directory.filePath("copy.pdf");
        const auto renamed = directory.filePath("renamed.pdf");
        auto makeDocument = [](const QString &fileName, const QString &title) {
            QPdfWriter writer(fileName);
            writer.setResolution(72);
            QPainter painter(&writer);
            for (int i = 1; i <= 8; ++i) {
                if (i > 1) writer.newPage();
                painter.drawText(50, 50, QString("%1, page %2").arg(title).arg(i));
            }
        };
        makeDocument(path, "Book");
        QVERIFY(QFile::copy(path, copy));
        QFile source(path);
        QVERIFY(source.open(QIODevice::ReadOnly));
        const auto checksum = QString::fromLatin1(
            QCryptographicHash::hash(source.readAll(), QCryptographicHash::Sha256).toHex());
        source.close();
        auto savedPages = [&] {
            return QSettings(readStatusPath, QSettings::IniFormat).value(checksum).toString();
        };
        {
            QSettings legacy(readStatusPath, QSettings::IniFormat);
            legacy.setValue(checksum, true);
            legacy.sync();
        }
        {
            Window window(sessionPath);
            QCoreApplication::processEvents();
            auto tabs = window.findChild<QTabWidget *>();
            auto progress = window.findChild<QLabel *>("documentReadingProgress");
            QVERIFY(progress);
            QVERIFY(progress->text().isEmpty());
            QVERIFY(window.openDocument(path));
            auto book = qobject_cast<PdfView *>(tabs->currentWidget());
            QCOMPARE(progress->text(), QString("0% viewed"));
            window.show();
            book->setZoom(2.0);
            book->goToPage(0);
            QTRY_COMPARE(progress->text(), QString("12% viewed"));
            book->goToPage(1);
            QTRY_COMPARE(progress->text(), QString("25% viewed"));
            book->goToPage(4);
            QTRY_COMPARE(progress->text(), QString("37% viewed"));
            QCOMPARE(progress->toolTip(), QString("3 of 8 pages viewed"));
            QTRY_COMPARE(savedPages(), QString("1-2,5"));
            book->goToPage(0);
            QCoreApplication::processEvents();
            QCOMPARE(progress->text(), QString("37% viewed"));
            QVERIFY(window.openDocument(copy));
            auto duplicate = qobject_cast<PdfView *>(tabs->currentWidget());
            book->goToPage(6); // Navigation in a hidden tab does not count as viewing.
            duplicate->setZoom(2.0);
            duplicate->goToPage(7);
            QTRY_COMPARE(progress->text(), QString("50% viewed"));
            window.closeTab(tabs->currentIndex());
            window.closeTab(tabs->currentIndex());
            QVERIFY(progress->text().isEmpty());
            QVERIFY(window.close());
            QCOMPARE(savedPages(), QString("1-2,5,8"));
        }
        QVERIFY(QFile::rename(path, renamed));
        makeDocument(path, "Revised book");
        {
            Window window(sessionPath);
            QCoreApplication::processEvents();
            auto tabs = window.findChild<QTabWidget *>();
            auto progress = window.findChild<QLabel *>("documentReadingProgress");
            QVERIFY(progress);
            QVERIFY(window.openDocument(renamed));
            QCOMPARE(progress->text(), QString("50% viewed"));
            QVERIFY(window.openDocument(path));
            QCOMPARE(progress->text(), QString("0% viewed"));
            tabs->setCurrentIndex(0);
            QCOMPARE(progress->text(), QString("50% viewed"));
        }
    }
    void sessionRecovery() {
        QTemporaryDir directory;
        const auto sessionPath = directory.filePath("state/session.json");
        const auto firstPath = directory.filePath("first.pdf");
        const auto secondPath = directory.filePath("second.pdf");
        for (const auto &path : {firstPath, secondPath}) {
            QPdfWriter writer(path);
            writer.setResolution(72);
            QPainter painter(&writer);
            for (int i = 0; i < 3; ++i) {
                if (i) writer.newPage();
                painter.drawText(50, 50, QString("Page %1").arg(i + 1));
            }
        }
        {
            Window window(sessionPath, 50);
            window.show();
            QTest::qWait(20); // Let startup restoration complete before opening documents.
            window.openDocument(firstPath);
            auto tabs = window.findChild<QTabWidget *>();
            auto first = qobject_cast<PdfView *>(tabs->currentWidget());
            first->setZoom(2.0);
            first->horizontalScrollBar()->setValue(120);
            first->verticalScrollBar()->setValue(1300);
            window.openDocument(secondPath);
            auto second = qobject_cast<PdfView *>(tabs->currentWidget());
            second->setFit(PdfView::Fit::Page);
            second->goToPage(1);
            tabs->setCurrentIndex(0);
            QTRY_VERIFY_WITH_TIMEOUT(QFileInfo::exists(sessionPath), 2000);
            // Verify a subsequent periodic save contains recent changes, without closing.
            first->verticalScrollBar()->setValue(1450);
            auto savedPosition = [&] {
                QFile file(sessionPath);
                if (!file.open(QIODevice::ReadOnly)) return -1;
                return QJsonDocument::fromJson(file.readAll()).object().value("documents")
                    .toArray().at(0).toObject().value("vertical").toInt();
            };
            QTRY_COMPARE_WITH_TIMEOUT(savedPosition(), 1450, 2000);
        } // Destroy without closeEvent: recovery must use the periodic checkpoint.
        {
            Window window(sessionPath);
            window.show();
            auto tabs = window.findChild<QTabWidget *>();
            QTRY_COMPARE(tabs->count(), 2);
            QTest::qWait(30);
            QCOMPARE(tabs->currentIndex(), 0);
            QCOMPARE(tabs->tabText(0), QString("first.pdf"));
            auto first = qobject_cast<PdfView *>(tabs->widget(0));
            auto second = qobject_cast<PdfView *>(tabs->widget(1));
            QCOMPARE(first->zoom(), 2.0);
            QCOMPARE(first->horizontalScrollBar()->value(), 120);
            QCOMPARE(first->verticalScrollBar()->value(), 1450);
            QCOMPARE(second->fitMode(), PdfView::Fit::Page);
            tabs->setCurrentIndex(1);
            second->setZoom(1.7);
            second->verticalScrollBar()->setValue(800);
            window.close(); // Must save immediately, before the five-second timer.
        }
        {
            Window window(sessionPath);
            window.show();
            auto tabs = window.findChild<QTabWidget *>();
            QTRY_COMPARE(tabs->count(), 2);
            QCOMPARE(tabs->currentIndex(), 1);
            auto second = qobject_cast<PdfView *>(tabs->currentWidget());
            QCOMPARE(second->zoom(), 1.7);
            QCOMPARE(second->verticalScrollBar()->value(), 800);
        }
        QVERIFY(QFile::remove(firstPath));
        {
            Window window(sessionPath);
            window.show();
            QTest::qWait(30);
            auto tabs = window.findChild<QTabWidget *>();
            QCOMPARE(tabs->count(), 1);
            QCOMPARE(tabs->tabText(0), QString("second.pdf"));
            window.closeTab(0);
            window.close();
        }
        {
            Window window(sessionPath);
            window.show();
            QTest::qWait(30);
            auto tabs = window.findChild<QTabWidget *>();
            QCOMPARE(tabs->count(), 1);
            QCOMPARE(qobject_cast<PdfView *>(tabs->currentWidget())->pageCount(), 0);
        }
        QFile corrupt(sessionPath);
        QVERIFY(corrupt.open(QIODevice::WriteOnly | QIODevice::Truncate));
        corrupt.write("{broken");
        corrupt.close();
        Window window(sessionPath);
        window.show();
        QTest::qWait(30);
        QCOMPARE(window.findChild<QTabWidget *>()->count(), 1);
        QVERIFY(window.statusBar()->currentMessage().contains("invalid"));
    }
    void duplicateOpen_data() {
        QTest::addColumn<QString>("extension");
        QTest::newRow("PDF") << QString("pdf");
        QTest::newRow("EPUB") << QString("epub");
    }
    void duplicateOpen() {
        QFETCH(QString, extension);
        QTemporaryDir directory;
        QVERIFY(directory.isValid());
        const auto path = directory.filePath("book." + extension);
        if (extension == "epub") {
            makeBook(path, false, "3.0");
        } else {
            QPdfWriter writer(path);
            writer.setResolution(72);
            QPainter painter(&writer);
            painter.drawText(50, 100, "needle on first page");
            writer.newPage();
            painter.drawText(50, 100, "needle on second page");
        }
        QVERIFY(QDir(directory.path()).mkdir("other"));
        const auto otherPath = directory.filePath("other/book." + extension);
        QVERIFY(QFile::copy(path, otherPath));
        Window window;
        window.show();
        QVERIFY(window.openDocument(path));
        auto tabs = window.findChild<QTabWidget *>();
        auto original = qobject_cast<PdfView *>(tabs->currentWidget());
        original->search("needle");
        QTRY_VERIFY(!original->isSearching());
        original->nextMatch();
        const int match = original->currentMatch();
        original->setZoom(1.8);
        original->goToPage(1);
        const int position = original->verticalScrollBar()->value();
        QVERIFY(window.openDocument(path)); // Reopening the active file also preserves state.
        QCOMPARE(tabs->count(), 1);
        QCOMPARE(tabs->currentWidget(), original);
        QVERIFY(window.openDocument(otherPath)); // Same name and contents, different file.
        QCOMPARE(tabs->count(), 2);
        auto other = tabs->currentWidget();
        QVERIFY(other != original);
        const QStringList aliases{
            path,
            QDir::current().relativeFilePath(path),
            directory.filePath("other/../book." + extension),
#ifdef Q_OS_WIN
            QDir::toNativeSeparators(path.toUpper()),
#endif
        };
        for (const auto &alias : aliases) {
            tabs->setCurrentWidget(other);
            QVERIFY(window.openDocument(alias));
            QCOMPARE(tabs->count(), 2);
            QCOMPARE(tabs->currentWidget(), original);
            QCOMPARE(original->zoom(), 1.8);
            QCOMPARE(original->verticalScrollBar()->value(), position);
            QCOMPARE(original->searchText(), QString("needle"));
            QCOMPARE(original->currentMatch(), match);
            QCOMPARE(window.findChild<QComboBox *>()->currentText(), QString("180%"));
        }
#ifndef Q_OS_WIN
        const auto link = directory.filePath("linked." + extension);
        QVERIFY(QFile::link(path, link));
        tabs->setCurrentWidget(other);
        QVERIFY(window.openDocument(link));
        QCOMPARE(tabs->count(), 2);
        QCOMPARE(tabs->currentWidget(), original);
#endif
        window.closeTab(tabs->indexOf(original));
        QVERIFY(window.openDocument(path)); // Closing removes the file from the open set.
        QCOMPARE(tabs->count(), 2);
        QVERIFY(tabs->currentWidget() != other);
    }
    void multipleTabs() {
        QTemporaryDir directory;
        const auto firstPath = directory.filePath("first.pdf");
        const auto secondPath = directory.filePath("second.pdf");
        for (const auto &path : {firstPath, secondPath}) {
            QPdfWriter writer(path);
            writer.setResolution(72);
            QPainter painter(&writer);
            painter.drawText(50, 50, path);
            writer.newPage();
            painter.drawText(50, 50, "Second page");
        }
        Window window;
        window.show();
        window.activateWindow();
        QVERIFY(QTest::qWaitForWindowActive(&window));
        auto tabs = window.findChild<QTabWidget *>();
        QVERIFY(tabs);
        QCOMPARE(tabs->count(), 1);
        window.openDocument(firstPath);
        QCOMPARE(tabs->count(), 1); // The welcome tab is replaced.
        auto first = qobject_cast<PdfView *>(tabs->currentWidget());
        QVERIFY(first);
        auto document = FPDF_LoadDocument(firstPath.toUtf8().constData(), nullptr);
        QVERIFY(document);
        FS_SIZEF pageSize{};
        QVERIFY(FPDF_GetPageSizeByIndexF(document, 0, &pageSize));
        FPDF_CloseDocument(document);
        QCOMPARE(first->zoom(), first->viewport()->width() * 0.80 / pageSize.width);
        QCOMPARE(first->verticalScrollBar()->value(), 0);
        first->setZoom(1.5);
        first->goToPage(1);
        const int position = first->verticalScrollBar()->value();
        window.openDocument(secondPath);
        QCOMPARE(tabs->count(), 2);
        auto second = qobject_cast<PdfView *>(tabs->currentWidget());
        QVERIFY(second != first);
        QCOMPARE(second->zoom(), second->viewport()->width() * 0.80 / pageSize.width);
        second->setZoom(0.5);
        tabs->setCurrentIndex(0);
        QCOMPARE(first->zoom(), 1.5);
        QCOMPARE(first->verticalScrollBar()->value(), position);
        QCOMPARE(window.findChild<QComboBox *>()->currentText(), QString("150%"));
        QCOMPARE(window.findChild<QSpinBox *>()->value(), 2);
        QVERIFY(window.windowTitle().startsWith("first.pdf"));
        QTest::keyClick(tabs, Qt::Key_Tab, Qt::ControlModifier);
        QCOMPARE(tabs->currentWidget(), second);
        QCOMPARE(window.findChild<QComboBox *>()->currentText(), QString("50%"));
        second->setFocus();
        QTest::keyClick(second, Qt::Key_W, Qt::ControlModifier);
        QCOMPARE(tabs->count(), 1);
        QCOMPARE(tabs->currentWidget(), first);
        QCOMPARE(first->zoom(), 1.5);
        window.closeTab(0);
        QCOMPARE(tabs->count(), 1);
        QCOMPARE(qobject_cast<PdfView *>(tabs->currentWidget())->pageCount(), 0);
        QVERIFY(!window.findChild<QComboBox *>()->isEnabled());
        window.openDocument(secondPath);
        QCOMPARE(tabs->count(), 1);
        QCOMPARE(qobject_cast<PdfView *>(tabs->currentWidget())->pageCount(), 2);
    }
    void readingWorkflow() {
        QTemporaryDir directory;
        const auto path = directory.filePath(QString::fromUtf8("sample-é.pdf"));
        {
            QPdfWriter writer(path);
            writer.setResolution(72);
            QPainter painter(&writer);
            painter.fillRect(QRect(0, 0, 400, 400), Qt::red);
            writer.newPage();
            painter.fillRect(QRect(0, 0, 400, 400), Qt::blue);
            writer.newPage();
            painter.fillRect(QRect(0, 0, 400, 400), Qt::green);
        }
        PdfView view;
        view.resize(800, 700);
        view.show();
        QString error;
        QVERIFY2(view.open(path, {}, &error), qPrintable(error));
        QTest::qWait(30);
        QCOMPARE(view.pageCount(), 3);
        QVERIFY(view.verticalScrollBar()->maximum() > view.viewport()->height());
        auto image = view.viewport()->grab().toImage();
        QVERIFY(image.pixelColor(image.width() / 2, 150).red() > 200);
        QVERIFY(image.pixelColor(image.width() / 2, 150).blue() < 50);
        view.goToPage(1);
        QCOMPARE(view.currentPage(), 1);
        image = view.viewport()->grab().toImage();
        QVERIFY(image.pixelColor(image.width() / 2, 150).blue() > 200);
        QVERIFY(image.pixelColor(image.width() / 2, 150).red() < 50);
        view.setZoom(2);
        QCOMPARE(view.zoom(), 2.0);
        QCOMPARE(view.currentPage(), 1);
        QVERIFY(view.horizontalScrollBar()->maximum() > 0);
        QWheelEvent wheel(QPointF(300, 300), QPointF(300, 300), {}, QPoint(0, 120),
                          Qt::NoButton, Qt::ControlModifier, Qt::NoScrollPhase, false);
        QApplication::sendEvent(view.viewport(), &wheel);
        QVERIFY(view.zoom() > 2);
        view.setZoom(100);
        QCOMPARE(view.zoom(), 5.0);
        view.setZoom(0.001);
        QCOMPARE(view.zoom(), 0.1);
        view.setFit(PdfView::Fit::Width);
        const double oldZoom = view.zoom();
        view.resize(1000, 700);
        QTest::qWait(20);
        QVERIFY(view.zoom() > oldZoom);
        view.setFit(PdfView::Fit::Page);
        QVERIFY(view.zoom() < oldZoom);
        QFile invalid(directory.filePath("invalid.pdf"));
        QVERIFY(invalid.open(QIODevice::WriteOnly));
        invalid.write("not a PDF");
        invalid.close();
        QVERIFY(!view.open(invalid.fileName(), {}, &error));
        QCOMPARE(view.pageCount(), 3); // Failed opens preserve the current document.
        view.goToPage(2);
        QVERIFY(view.open(path, {}, &error));
        QCOMPARE(view.currentPage(), 0);
        QCOMPARE(view.verticalScrollBar()->value(), 0);
    }
    void scrollbarTrackDrag_data() {
        QTest::addColumn<bool>("horizontal");
        QTest::addColumn<int>("initialValue");
        QTest::newRow("vertical-below") << false << 0;
        QTest::newRow("vertical-above") << false << 1000;
        QTest::newRow("horizontal-after") << true << 0;
        QTest::newRow("horizontal-before") << true << 1000;
    }
    void scrollbarTrackDrag() {
        QFETCH(bool, horizontal);
        QFETCH(int, initialValue);
        QScrollBar bar(horizontal ? Qt::Horizontal : Qt::Vertical);
        bar.resize(horizontal ? QSize(400, 20) : QSize(20, 400));
        bar.setRange(0, 1000);
        bar.setPageStep(100);
        bar.setValue(initialValue);
        bar.show();
        const auto center = bar.rect().center();
        QTest::mousePress(&bar, Qt::LeftButton, Qt::NoModifier, center);
        QVERIFY(bar.isSliderDown());
        QVERIFY(bar.value() != initialValue);
        const int pressedValue = bar.value();
        const auto moved = center + (horizontal ? QPoint(60, 0) : QPoint(0, 60));
        QMouseEvent drag(QEvent::MouseMove, moved, bar.mapToGlobal(moved),
                         Qt::NoButton, Qt::LeftButton, Qt::NoModifier);
        QApplication::sendEvent(&bar, &drag);
        QVERIFY(bar.value() > pressedValue);
        QTest::mouseRelease(&bar, Qt::LeftButton, Qt::NoModifier, moved);
        QVERIFY(!bar.isSliderDown());
        const int releasedValue = bar.value();
        QTest::mouseMove(&bar, center);
        QCOMPARE(bar.value(), releasedValue);
    }
    void scrollbarAtRightEdge_data() {
        QTest::addColumn<double>("fraction");
        QTest::newRow("whole-pixel") << 0.0;
        QTest::newRow("125-percent") << 0.2;
        QTest::newRow("150-percent") << 1.0 / 3.0;
        QTest::newRow("175-percent") << 3.0 / 7.0;
        QTest::newRow("200-percent") << 0.5;
        QTest::newRow("400-percent") << 0.75;
    }
    void nativeScrollbarAtScreenEdge() {
#ifdef Q_OS_WIN
        if (QGuiApplication::platformName() != "windows")
            QSKIP("Requires the Windows platform plugin");
        QTemporaryDir directory;
        const auto path = directory.filePath("native-edge.pdf");
        {
            QPdfWriter writer(path);
            QPainter painter(&writer);
            painter.drawText(50, 100, "First page");
            writer.newPage();
            painter.drawText(50, 100, "Second page");
        }
        Window window;
        window.showMaximized();
        QVERIFY(window.openDocument(path));
        QVERIFY(QTest::qWaitForWindowExposed(&window));
        auto scrollbar = window.findChild<PdfView *>()->verticalScrollBar();
        const auto hwnd = reinterpret_cast<HWND>(window.winId());
        MONITORINFO monitor{sizeof(MONITORINFO)};
        QVERIFY(GetMonitorInfoW(MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST), &monitor));
        RECT client;
        QVERIFY(GetClientRect(hwnd, &client));
        POINT edge{monitor.rcMonitor.right - 1, (monitor.rcWork.top + monitor.rcWork.bottom) / 2};
        POINT local = edge;
        QVERIFY(ScreenToClient(hwnd, &local));
        if (local.x != client.right - 1)
            QSKIP("The monitor's right edge is outside the maximized client area");
        scrollbar->setValue(0);
        SendMessageW(hwnd, WM_MOUSEWHEEL, MAKEWPARAM(0, WORD(-WHEEL_DELTA)), MAKELPARAM(edge.x, edge.y));
        QCoreApplication::processEvents();
        const bool wheelScrolled = scrollbar->value() > 0;
        scrollbar->setValue(0);
        SendMessageW(hwnd, WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(local.x, local.y));
        QCoreApplication::processEvents();
        const bool sliderDown = scrollbar->isSliderDown();
        const int afterClick = scrollbar->value();
        SendMessageW(hwnd, WM_MOUSEMOVE, MK_LBUTTON, MAKELPARAM(local.x, local.y + 100));
        QCoreApplication::processEvents();
        const int afterDrag = scrollbar->value();
        SendMessageW(hwnd, WM_LBUTTONUP, 0, MAKELPARAM(local.x, local.y + 100));
        QCoreApplication::processEvents();
        QVERIFY(wheelScrolled);
        QVERIFY(sliderDown);
        QVERIFY(afterClick > 0);
        QVERIFY(afterDrag > afterClick);
        QVERIFY(!scrollbar->isSliderDown());
#else
        QSKIP("Requires Windows");
#endif
    }
    void scrollbarAtRightEdge() {
        QFETCH(double, fraction);
        QTemporaryDir directory;
        const auto path = directory.filePath("edge.pdf");
        {
            QPdfWriter writer(path);
            QPainter painter(&writer);
            painter.drawText(50, 100, "First page");
            writer.newPage();
            painter.drawText(50, 100, "Second page");
        }
        Window window;
        window.showMaximized();
        QVERIFY(window.openDocument(path));
        QTest::qWait(50);
        auto view = window.findChild<PdfView *>();
        auto scrollbar = view->verticalScrollBar();
        QVERIFY(scrollbar->maximum() > 0);
        const QPointF wheelPosition(window.width() - 1 + fraction,
            scrollbar->mapTo(&window, scrollbar->rect().center()).y());
        auto wheel = [&](int delta) {
            QWheelEvent event(wheelPosition, window.mapToGlobal(wheelPosition), {},
                              QPoint(0, delta), Qt::NoButton, Qt::NoModifier,
                              Qt::NoScrollPhase, false);
            QCoreApplication::sendEvent(window.windowHandle(), &event);
        };
        scrollbar->setValue(0);
        wheel(-120);
        QVERIFY(scrollbar->value() > 0);
        const int afterWheelDown = scrollbar->value();
        wheel(120);
        QVERIFY(scrollbar->value() < afterWheelDown);
        auto mouse = [&](QEvent::Type type, int y) {
            // Send fractional coordinates through the window, so Qt must pick
            // the target widget just as it does for native high-DPI input.
            const QPointF position(window.width() - 1 + fraction,
                                   scrollbar->mapTo(&window, QPoint(0, y)).y());
            const auto button = type == QEvent::MouseMove ? Qt::NoButton : Qt::LeftButton;
            const auto buttons = type == QEvent::MouseButtonRelease ? Qt::NoButton : Qt::LeftButton;
            QMouseEvent event(type, position, position, window.mapToGlobal(position),
                              button, buttons, Qt::NoModifier);
            QCoreApplication::sendEvent(window.windowHandle(), &event);
        };
        scrollbar->setValue(scrollbar->maximum());
        const int before = scrollbar->value();
        mouse(QEvent::MouseButtonPress, 5);
        mouse(QEvent::MouseButtonRelease, 5);
        QVERIFY(scrollbar->value() < before);
        scrollbar->setValue(before);
        mouse(QEvent::MouseButtonPress, scrollbar->height() / 2);
        QVERIFY(scrollbar->isSliderDown());
        QVERIFY(scrollbar->value() < before);
        const int afterTrackClick = scrollbar->value();
        mouse(QEvent::MouseMove, scrollbar->height() / 2 + 60);
        QVERIFY(scrollbar->value() > afterTrackClick);
        mouse(QEvent::MouseButtonRelease, scrollbar->height() / 2 + 60);
        QVERIFY(!scrollbar->isSliderDown());
        scrollbar->setValue(0);
        QStyleOptionSlider option;
        option.initFrom(scrollbar);
        option.orientation = Qt::Vertical;
        option.minimum = scrollbar->minimum();
        option.maximum = scrollbar->maximum();
        option.pageStep = scrollbar->pageStep();
        option.sliderPosition = option.sliderValue = 0;
        const auto thumb = scrollbar->style()->subControlRect(
            QStyle::CC_ScrollBar, &option, QStyle::SC_ScrollBarSlider, scrollbar);
        mouse(QEvent::MouseButtonPress, thumb.center().y());
        mouse(QEvent::MouseMove, thumb.center().y() + 100);
        mouse(QEvent::MouseButtonRelease, thumb.center().y() + 100);
        QVERIFY(scrollbar->value() > 0);
    }
};
QTEST_MAIN(ViewerTests)
#include "viewer_tests.moc"
