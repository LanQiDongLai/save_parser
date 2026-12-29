#include "mapviewer/MapViewerWidget.h"

#include <QAction>
#include <QApplication>
#include <QFileDialog>
#include <QImage>
#include <QLabel>
#include <QMainWindow>
#include <QMenu>
#include <QMenuBar>
#include <QPixmap>
#include <QStatusBar>

#include <cstdlib>
#include <string>

int main(int argc, char* argv[])
{
	QApplication app(argc, argv);

	QMainWindow window;
	window.setWindowTitle(QStringLiteral("mcvc 地图查看器"));

	auto* viewer = new MapViewerWidget(&window);
	window.setCentralWidget(viewer);
	window.resize(1100, 760);

	auto* status = new QLabel(QStringLiteral("就绪"));
	window.statusBar()->addWidget(status);

	QMenu* fileMenu = window.menuBar()->addMenu(QStringLiteral("文件(&F)"));
	QAction* openAction = fileMenu->addAction(QStringLiteral("打开存档…"));
	openAction->setShortcut(QKeySequence::Open);
	QObject::connect(openAction, &QAction::triggered, [&window, viewer, status]() {
		const QString dir = QFileDialog::getExistingDirectory(&window, QStringLiteral("选择存档根目录"));
		if (dir.isEmpty())
			return;
		std::string error;
		if (!viewer->setWorld(dir.toStdString(), &error))
			status->setText(QStringLiteral("打开失败：") + QString::fromStdString(error));
		else
			status->setText(QStringLiteral("已加载：") + dir);
	});
	fileMenu->addSeparator();
	QAction* quitAction = fileMenu->addAction(QStringLiteral("退出"));
	quitAction->setShortcut(QKeySequence::Quit);
	QObject::connect(quitAction, &QAction::triggered, &app, &QApplication::quit);

	QObject::connect(viewer, &MapViewerWidget::hovered, [viewer, status](int blockX, int blockZ) {
		if (!viewer->hasWorld())
			return;
		const QString name = QString::fromStdString(viewer->blockNameAt(blockX, blockZ));
		status->setText(QStringLiteral("(%1, %2)  %3").arg(blockX).arg(blockZ).arg(name));
	});

	// 默认尝试打开 MCVC_SAVE 或 ./saves。
	const char* save = std::getenv("MCVC_SAVE");
	const std::string defaultSave = save && *save ? save : "saves";
	std::string error;
	if (viewer->setWorld(defaultSave, &error))
		status->setText(QStringLiteral("已加载：") + QString::fromStdString(defaultSave));

	window.show();

	// 便于无头验证/导出：设置 MCVC_SCREENSHOT=/path/out.png 时，渲染一帧后保存并退出。
	const char* screenshot = std::getenv("MCVC_SCREENSHOT");
	if (screenshot && *screenshot) {
		app.processEvents();
		const QImage image = window.grab().toImage();
		image.save(QString::fromUtf8(screenshot));
		return 0;
	}

	return app.exec();
}
