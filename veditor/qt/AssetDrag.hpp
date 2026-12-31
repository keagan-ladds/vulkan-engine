#pragma once

// Assets dragged from the Assets panel: onto the view, a field, or a panel of your own.

#include <QMimeData>

#include <optional>
#include <string>

namespace veditor {

/// The drag's data format: an asset path ("models/hut.gltf") as UTF-8.
inline const QString kAssetFormat = "application/x-veditor-asset";

/// What a drag of the asset `path` carries.
inline QMimeData* assetDragData(const std::string& path)
{
    auto* data = new QMimeData;
    data->setData(kAssetFormat, QByteArray::fromStdString(path));
    return data;
}

/// The asset a drag carries, or nothing if it is something else.
inline std::optional<std::string> draggedAsset(const QMimeData* data)
{
    if (!data || !data->hasFormat(kAssetFormat)) return std::nullopt;
    return data->data(kAssetFormat).toStdString();
}

} // namespace veditor
