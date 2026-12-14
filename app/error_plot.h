#pragma once

#include <QVector>
#include <QWidget>

// Đồ thị sai số PID e = R - L dạng bậc thang (-1, 0, +1) trong cửa sổ trượt 10 giây.
class ErrorPlot : public QWidget {
public:
    explicit ErrorPlot(QWidget *parent = nullptr);

    void clear();
    void append(double timeSec, double errorValue);
    bool isEmpty() const { return samples.isEmpty(); }

protected:
    void paintEvent(QPaintEvent *event) override;

private:
    struct Point {
        double t;
        double e;
    };
    QVector<Point> samples;
};
