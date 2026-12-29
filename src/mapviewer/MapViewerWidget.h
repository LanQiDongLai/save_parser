#pragma once

#include <QWidget>

#include <cstdint>
#include <filesystem>
#include <list>
#include <memory>
#include <string>
#include <unordered_map>

#include "mapviewer/SurfaceRenderer.h"

// 2D top-down map viewer for a Minecraft world. Renders each visible block as
// one pixel (scaled by the zoom level), colored by the topmost non-air block.
// Supports wheel zoom and drag panning.
class MapViewerWidget : public QWidget {
	Q_OBJECT

public:
	explicit MapViewerWidget(QWidget* parent = nullptr);
	~MapViewerWidget() override;

	// Opens a world root (level.dat / dimensions/ / region/). Renders the
	// overworld dimension when present, otherwise the first one found.
	bool setWorld(const std::filesystem::path& worldRoot, std::string* error = nullptr);
	bool hasWorld() const { return !regionDir_.empty(); }

	void centerOn(int blockX, int blockZ);
	int zoom() const { return zoom_; }

	// Block state name at world block coordinates ("" when no world is loaded).
	std::string blockNameAt(int blockX, int blockZ);

signals:
	void hovered(int blockX, int blockZ);

protected:
	void paintEvent(QPaintEvent* event) override;
	void mousePressEvent(QMouseEvent* event) override;
	void mouseMoveEvent(QMouseEvent* event) override;
	void mouseReleaseEvent(QMouseEvent* event) override;
	void wheelEvent(QWheelEvent* event) override;

private:
	std::shared_ptr<mcvc::ChunkSurface> chunkMap(int chunkX, int chunkZ);
	std::shared_ptr<mcvc::ChunkSurface> renderChunk(int chunkX, int chunkZ);
	void clearCache();

	std::filesystem::path regionDir_;
	double centerX_ = 0.0;
	double centerZ_ = 0.0;
	int zoom_ = 2;

	bool dragging_ = false;
	QPoint lastPos_;

	size_t maxChunks_ = 160;
	std::unordered_map<uint64_t,
	                   std::pair<std::shared_ptr<mcvc::ChunkSurface>,
	                             std::list<uint64_t>::iterator>>
	    cache_;
	std::list<uint64_t> lru_;
};
