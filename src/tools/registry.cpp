// The list of tools, and the small helpers every tool shares.
#include "canvas.h"

CanvasTool::CanvasTool(Canvas *canvas) : canvas(canvas), doc(canvas->document()) {}

ToolOption sliderOption(const QString &label, int low, int high, std::function<int()> get,
                        std::function<void(int)> set, const QString &tip)
{
    ToolOption o;
    o.kind = ToolOption::Slider;
    o.label = label;
    o.low = low;
    o.high = high;
    o.get = std::move(get);
    o.set = std::move(set);
    o.tip = tip;
    return o;
}

ToolOption checkOption(const QString &label, std::function<int()> get, std::function<void(int)> set,
                       const QString &tip)
{
    ToolOption o = sliderOption(label, 0, 1, std::move(get), std::move(set), tip);
    o.kind = ToolOption::Check;
    return o;
}

ToolOption choiceOption(const QString &label, const QStringList &choices, std::function<int()> get,
                        std::function<void(int)> set, const QString &tip)
{
    ToolOption o = sliderOption(label, 0, int(choices.size()) - 1, std::move(get), std::move(set), tip);
    o.kind = ToolOption::Choice;
    o.choices = choices;
    return o;
}

ToolOption thicknessOption(Canvas *canvas)
{
    return sliderOption("Thickness", 1, 40, [canvas] { return int(canvas->settings.width); },
                        [canvas](int v) { canvas->settings.width = v; }, "How heavy the line is.");
}

const QVector<ToolInfo> &toolList()
{
    static const QVector<ToolInfo> list = {
        {Tool::Select, "Select", Qt::Key_V,
         "Click a shape to pick it and drag to move it. The round knob turns it. Drag a line's middle to bend it.",
         true, true, makeSelectTool},
        {Tool::Pencil, "Pencil", Qt::Key_P,
         "Hold the mouse button and drag to draw. Wheel zooms, Space+drag moves the page.", true, false,
         makePencilTool},
        {Tool::Brush, "Brush", Qt::Key_B, "Drag to paint with the fill colour.", false, true, makeBrushTool},
        {Tool::Line, "Line", Qt::Key_L,
         "Drag to draw a straight line. Hold Shift to keep it level, upright or diagonal.", true, false,
         makeLineTool},
        {Tool::Rect, "Rectangle", Qt::Key_R,
         "Drag to draw a rectangle. Hold Shift for a square, Alt to draw from the middle.", true, true,
         makeRectTool},
        {Tool::Oval, "Oval", Qt::Key_O,
         "Drag to draw an oval. Hold Shift for a circle, Alt to draw from the middle.", true, true, makeOvalTool},
        {Tool::Bucket, "Bucket", Qt::Key_F, "Click inside a shape to pour the fill colour into it.", false, true,
         makeBucketTool},
        {Tool::Eraser, "Eraser", Qt::Key_E, "Drag to rub out. Wheel zooms, Space+drag moves the page.", false,
         false, makeEraserTool},
        {Tool::Eyedropper, "Picker", Qt::Key_I, "Click a line or a filled area to use its colour.", true, true,
         makeEyedropperTool},
        {Tool::Text, "Words", Qt::Key_T, "Click to add words, or click words you typed to change them.", false, true,
         makeTextTool},
    };
    return list;
}

const ToolInfo &toolInfo(Tool tool) { return toolList()[int(tool)]; }
