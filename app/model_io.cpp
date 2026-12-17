#include "model_io.h"

#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonParseError>
#include <cmath>

namespace {

constexpr qint64 kMaxModelFileBytes = 1024 * 1024;

bool parseTreeNode(const QJsonObject &obj, lf::Node &node, QString &error) {
    for (const char *key : {"feature", "left", "right", "label", "threshold"}) {
        if (!obj.contains(key) || !obj[key].isDouble()) {
            error = "Node thiếu/sai kiểu trường";
            return false;
        }
    }
    for (const char *key : {"feature", "left", "right", "label"}) {
        const double v = obj[key].toDouble();
        if (v != std::floor(v)) {
            error = "Chỉ số node phải nguyên";
            return false;
        }
    }

    node = {
        obj["feature"].toInt(-999),
        obj["left"].toInt(-999),
        obj["right"].toInt(-999),
        obj["label"].toInt(-999),
        obj["threshold"].toDouble(),
    };
    return true;
}

} // namespace

bool loadTree(const QString &path, lf::Tree &tree, QString &error) {
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly) || file.size() > kMaxModelFileBytes) {
        error = "Không đọc được mô hình hoặc file > 1 MiB";
        return false;
    }

    QJsonParseError pe;
    const QJsonDocument doc = QJsonDocument::fromJson(file.readAll(), &pe);
    const QJsonObject obj = doc.object();
    if (pe.error != QJsonParseError::NoError ||
        obj["schema"].toString() != "lf-tree-v1" ||
        obj["task"].toString() != "current_state") {
        error = "Sai JSON/schema/task; chỉ hỗ trợ lf-tree-v1 / current_state";
        return false;
    }

    const QJsonArray names = obj["features"].toArray();
    if (names.size() != lf::FeatureCount) {
        error = "Sai số đặc trưng";
        return false;
    }
    for (int i = 0; i < names.size(); ++i) {
        if (names[i].toString() != lf::FeatureNames[i]) {
            error = "Sai thứ tự đặc trưng";
            return false;
        }
    }

    if (obj["classes"].toArray() != QJsonArray{"stable", "oscillating", "risk"}) {
        error = "Sai thứ tự nhãn";
        return false;
    }

    const QJsonObject cfg = obj["config"].toObject();
    lf::Tree candidate;
    candidate.config.windowMs = cfg["window_ms"].toInt(-1);
    candidate.config.deadband = cfg["deadband"].toDouble(-1);
    candidate.config.maxGapMs = cfg["max_gap_ms"].toInt(-1);
    candidate.id = obj["model_id"].toString().toStdString();
    candidate.realData = (obj["training_source"].toString() == "real");

    if (candidate.id.empty() || !obj["nodes"].isArray()) {
        error = "Thiếu model_id/nodes";
        return false;
    }

    for (const QJsonValue &val : obj["nodes"].toArray()) {
        lf::Node node;
        if (!parseTreeNode(val.toObject(), node, error)) {
            return false;
        }
        candidate.nodes.push_back(node);
    }

    std::string validateError;
    if (!candidate.validate(validateError)) {
        error = QString::fromStdString(validateError);
        return false;
    }

    tree = std::move(candidate);
    return true;
}
