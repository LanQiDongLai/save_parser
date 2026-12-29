#include "mapviewer/MapViewerWidget.h"

#include "core/nbt.h"
#include "core/region_io.h"

#include <QColor>
#include <QImage>
#include <QMouseEvent>
#include <QPainter>
#include <QWheelEvent>

#include <algorithm>
#include <cmath>

namespace {

constexpr uint32_t kVoidColor = 0x001A1E26;
constexpr uint32_t kMaxZoom = 32;

int floorDiv(int value, int divisor)
{
	int quotient = value / divisor;
	if ((value % divisor) < 0)
		--quotient;
	return quotient;
}

int floorMod(int value, int divisor)
{
	int remainder = value % divisor;
	if (remainder < 0)
		remainder += divisor;
	return remainder;
}

uint64_t pairKey(int a, int b)
{
	return (uint64_t(uint32_t(a)) << 32) | uint32_t(b);
}

} // namespace

MapViewerWidget::MapViewerWidget(QWidget* parent)
    : QWidget(parent)
{
	setMouseTracking(true);
	setFocusPolicy(Qt::StrongFocus);
}

MapViewerWidget::~MapViewerWidget() = default;

bool MapViewerWidget::setWorld(const std::filesystem::path& worldRoot, std::string* error)
{
	std::vector<mcvc::Dimension> dimensions;
	std::string err;
	if (!mcvc::discoverDimensions(worldRoot, dimensions, err)) {
		if (error)
			*error = err;
		return false;
	}

	const mcvc::Dimension* chosen = nullptr;
	for (const mcvc::Dimension& dim : dimensions) {
		if (dim.name == "minecraft:overworld") {
			chosen = &dim;
			break;
		}
	}
	if (!chosen)
		chosen = &dimensions.front();

	regionDir_ = chosen->regionDir;
	clearCache();
	centerX_ = 0.0;
	centerZ_ = 0.0;
	update();
	return true;
}

void MapViewerWidget::centerOn(int blockX, int blockZ)
{
	centerX_ = blockX;
	centerZ_ = blockZ;
	update();
}

void MapViewerWidget::clearCache()
{
	cache_.clear();
	lru_.clear();
}

std::shared_ptr<mcvc::ChunkSurface> MapViewerWidget::chunkMap(int chunkX, int chunkZ)
{
	const uint64_t key = pairKey(chunkX, chunkZ);
	const auto it = cache_.find(key);
	if (it != cache_.end()) {
		lru_.splice(lru_.begin(), lru_, it->second.second);
		return it->second.first;
	}

	auto surface = renderChunk(chunkX, chunkZ);
	lru_.push_front(key);
	cache_[key] = {surface, lru_.begin()};
	if (cache_.size() > maxChunks_) {
		const uint64_t victim = lru_.back();
		lru_.pop_back();
		cache_.erase(victim);
	}
	return surface;
}

std::shared_ptr<mcvc::ChunkSurface> MapViewerWidget::renderChunk(int chunkX, int chunkZ)
{
	auto surface = std::make_shared<mcvc::ChunkSurface>();
	surface->colors.fill(kVoidColor);
	surface->heights.fill(-32000);
	surface->names.fill("minecraft:air");

	const int regionX = floorDiv(chunkX, 32);
	const int regionZ = floorDiv(chunkZ, 32);
	const std::filesystem::path regionFile =
	    regionDir_ / mcvc::regionFileName(regionX, regionZ);

	std::vector<uint8_t> nbt;
	std::string error;
	if (!mcvc::readChunk(regionFile, floorMod(chunkX, 32), floorMod(chunkZ, 32), nbt, error))
		return surface;
	if (nbt.empty())
		return surface;

	mcvc::ChunkBlocks blocks;
	if (!mcvc::decodeChunkBlocks(nbt.data(), nbt.size(), blocks, error))
		return surface;

	*surface = mcvc::computeChunkSurface(blocks, kVoidColor);
	return surface;
}

std::string MapViewerWidget::blockNameAt(int blockX, int blockZ)
{
	if (!hasWorld())
		return {};
	const auto surface = chunkMap(floorDiv(blockX, 16), floorDiv(blockZ, 16));
	const size_t column =
	    size_t(floorMod(blockZ, 16)) * 16 + size_t(floorMod(blockX, 16));
	return surface->names[column];
}

void MapViewerWidget::paintEvent(QPaintEvent*)
{
	QPainter painter(this);
	painter.fillRect(rect(), QColor(kVoidColor));

	if (!hasWorld()) {
		painter.setPen(Qt::white);
		painter.drawText(rect(), Qt::AlignCenter,
		                 QStringLiteral("尚未加载存档，请通过「文件 → 打开存档…」选择存档根目录"));
		return;
	}

	const int z = std::max(1, zoom_);
	const int width = this->width();
	const int height = this->height();
	if (width <= 0 || height <= 0)
		return;

	QImage image(width, height, QImage::Format_RGB32);

	const int blocksW = width / z + 2;
	const int blocksH = height / z + 2;
	const double startX = centerX_ - blocksW / 2.0;
	const double startZ = centerZ_ - blocksH / 2.0;

	for (int py = 0; py < height; ++py) {
		const int blockZ = int(std::floor(startZ + double(py) / z));
		const int chunkZ = floorDiv(blockZ, 16);
		const size_t columnZ = size_t(floorMod(blockZ, 16)) * 16;

		QRgb* line = reinterpret_cast<QRgb*>(image.scanLine(py));
		for (int px = 0; px < width; ++px) {
			const int blockX = int(std::floor(startX + double(px) / z));
			const auto surface = chunkMap(floorDiv(blockX, 16), chunkZ);
			line[px] = surface->colors[columnZ + size_t(floorMod(blockX, 16))];
		}
	}

	painter.drawImage(0, 0, image);
}

void MapViewerWidget::mousePressEvent(QMouseEvent* event)
{
	if (event->button() == Qt::LeftButton) {
		dragging_ = true;
		lastPos_ = event->pos();
	}
}

void MapViewerWidget::mouseMoveEvent(QMouseEvent* event)
{
	if (dragging_) {
		const QPoint delta = event->pos() - lastPos_;
		lastPos_ = event->pos();
		centerX_ -= double(delta.x()) / zoom_;
		centerZ_ -= double(delta.y()) / zoom_;
		update();
		return;
	}

	const int z = std::max(1, zoom_);
	const int blocksW = width() / z + 2;
	const int blocksH = height() / z + 2;
	const double startX = centerX_ - blocksW / 2.0;
	const double startZ = centerZ_ - blocksH / 2.0;
	const int blockX = int(std::floor(startX + double(event->pos().x()) / z));
	const int blockZ = int(std::floor(startZ + double(event->pos().y()) / z));
	emit hovered(blockX, blockZ);
}

void MapViewerWidget::mouseReleaseEvent(QMouseEvent* event)
{
	if (event->button() == Qt::LeftButton)
		dragging_ = false;
}

void MapViewerWidget::wheelEvent(QWheelEvent* event)
{
	if (!hasWorld())
		return;

	const int delta = event->angleDelta().y();
	int newZoom = zoom_ + (delta > 0 ? 1 : -1);
	newZoom = std::clamp(newZoom, 1, int(kMaxZoom));
	if (newZoom == zoom_)
		return;

	zoom_ = newZoom;
	update();
}
