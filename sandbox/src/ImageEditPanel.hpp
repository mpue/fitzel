#pragma once

#include <cstdint>
#include <functional>
#include <future>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include <imgui.h>

#include "ImageDoc.hpp"
#include "ImageMaterial.hpp"
#include "ImageTrace.hpp"
#include "UpscaleJob.hpp"
#include "fitzel/rhi/Types.hpp"

namespace comfy { struct Job; struct Workflow; }

// The editor's "Image editor" window (Assets menu): a small Photoshop for the
// textures a project is made of. Open a picture (file dialog, the project's
// image list, a file dropped on the window, a screenshot pasted from the
// clipboard), paint on it in layers with masks and layer styles, select (by
// colour range too), fill, filter, transform, resize -- and save it back, where
// the editor's asset watcher hands the new pixels to
// every material that uses them. A .psd keeps its layers.
//
// Laid out the way Photoshop is, so a hand that knows Photoshop finds its way:
// the tools in a column of icons on the left (the same letters on the keyboard),
// the active tool's options in a bar across the top, Color / Swatches and
// Layers / History on the right, the same menus and shortcuts (Ctrl+T, Ctrl+J,
// Ctrl+L, Ctrl+M, Alt+Backspace ...). Every icon says in its tooltip what it is
// and which key it has.
//
// "New image from prompt" (the menu bar's button, File menu, Ctrl+Alt+N) opens
// a window of its own that has ComfyUI make a picture from a sentence
// (ComfyUi.hpp); it opens in a tab, or lands on a layer of the open picture.
// The window stays while ComfyUI works -- the editor does too.
//
// Image > Generate normal map reads the picture's brightness as height and
// makes the map in a tab of its own (<name>_normal), live while its dialog is
// open; Save in assets then offers the texture's own folder.
//
// Image > Build material from layers makes the picture a material of the
// project: its layers' names say which is the normal map, the roughness, the
// metal ... (ImageMaterial.hpp), the rest is the colour. Built again, it
// updates the same material.
//
// File > Save in assets (Ctrl+Alt+S) puts the picture into the open project
// without a file dialog: a name, one of its folders (textures/ by default),
// PNG / JPG / TGA -- where the Assets browser and the materials find it.
//
// Several pictures at once, one tab each. The picture itself and every tool
// that writes into it live in ImageDoc.hpp (no GPU, no ImGui); this file is the
// window: the canvas, the tool column, the options bar, the panels and dialogs.
//
// Made to be used without a steady hand (see parkinson-tauglicher Editor):
//   * strokes write absolutely -- going over a spot again does not darken it;
//   * the brush trails the pointer on a string (stabiliser), and a line mode
//     paints straight lines from click to click, no dragging at all;
//   * selections, shapes, crops and gradients go click -- click (dragging works
//     too), the polygonal lasso is click by click, with an optional snap grid and
//     a "constrain" switch instead of Shift;
//   * every amount is a stepper, every action one undo step, nothing asks
//     "are you sure" -- closing a changed picture is the one second click.
//
// While the window has the keyboard it claims it the way a text field does
// (io.WantTextInput), so the editor's own shortcuts -- Ctrl+Z on the scene,
// Q/W/E, V, G -- stand aside while you paint.
namespace imageui {

// The tool column, in Photoshop's order.
enum class Tool { Move, Select, Lasso, Wand, Crop, Eyedropper, Brush, Clone, Eraser, Gradient, Fill,
                  Blur, Dodge, Text, Shape, Hand, Zoom, Count };

class ImageEditor {
public:
    struct Deps {
        const std::string&        currentProject;   // the open .fitzel ("" = none)
        std::string&              status;           // the editor's footer line
        std::vector<std::string>* drops = nullptr;  // files dropped on the editor this frame
        const float*              dropX = nullptr;  // ...and where (screen pixels)
        const float*              dropY = nullptr;
        // Image > Build material from layers hands the maps it wrote to the
        // editor's material library (MaterialBuild.hpp) and shows what this
        // says. Unset: the entry is greyed out.
        std::function<std::string(const img::MaterialMaps&)> buildMaterial = {};
    };
    explicit ImageEditor(Deps d);
    ~ImageEditor();
    ImageEditor(const ImageEditor&)            = delete;
    ImageEditor& operator=(const ImageEditor&) = delete;

    void panel(bool& show);
    // A tab for this file (the one it already has, if it is open). False + a
    // status line when it cannot be read.
    bool open(const std::string& path);
    void newImage(int w, int h, img::Color fill);
    // The window had the keyboard last frame.
    bool hasKeyboard() const;

    // For imagepanelcheck.
    img::Document* document();
    void setTool(Tool t);
    void setFirstSize(float w, float h) { m_firstW = w; m_firstH = h; }
    void setZoom(float z);
    void setColors(img::Color fg, img::Color bg) { m_fg = fg; m_bg = bg; }
    void setLineMode(bool on) { m_lineMode = on; }
    void setShape(int s) { m_shape = s; }
    void setPolyLasso(bool on) { m_polyLasso = on; }
    void setTone(int t) { m_tone = t; }
    void beginTransform() { if (View* v = cur()) startTransform(*v); }
    bool transforming() const { return m_xf.on; }
    bool cropping() const { return m_crop.on; }
    // Where a picture point was on screen in the last frame drawn.
    ImVec2 toScreen(ImVec2 p) const;
    // Open an adjustment or filter on the current picture, as its menu entry does.
    void startFilter(img::Filter f) { if (View* v = cur()) openFilter(*v, f); }
    void startCurves() { if (View* v = cur()) openCurves(*v); }
    // The Layer style dialog on the active layer, at effect `fx` (-1: blending options).
    void startStyle(int fx) { if (View* v = cur()) openStyle(*v, fx); }
    void startColorRange() { if (View* v = cur()) openColorRange(*v); }
    void setColorRange(const img::ColorRange& r) { m_range = r; if (View* v = cur()) applyColorRange(*v); }
    bool colorRangeOpen() const { return m_pane == Pane::ColorRange; }
    // File > Save in assets, on the current picture.
    void startSaveAsset() { if (View* v = cur()) openSaveAsset(*v); }
    bool saveAssetOpen() const { return m_pane == Pane::SaveAsset; }
    std::string saveAssetPath() const { return assetPath(); }
    // Image > Generate normal map, on the current picture.
    void startNormalMap() { if (View* v = cur()) openNormalMap(*v); }
    bool normalMapOpen() const { return m_pane == Pane::NormalMap; }
    // Image > Build material from layers, on the current picture.
    void startMaterial() { if (View* v = cur()) openMaterial(*v); }
    bool materialOpen() const { return m_pane == Pane::Material; }
    // Image > Trace to SVG, on the current picture: its outlines drawn over it
    // while the dialog is open, traced again on a worker as the settings move.
    void startTrace() { if (View* v = cur()) openTrace(*v); }
    bool traceOpen() const { return m_pane == Pane::Trace; }
    void setTrace(const imgtrace::Options& o) { m_trace = o; updateTrace(); }
    // The outlines for the settings as they are now (waits for the worker).
    const imgtrace::Result& traceResult();
    // Write them as an SVG drawing; with `extrude`, hand the file to extrudeSvg
    // after. Closes the dialog when it worked.
    bool saveTrace(const std::string& path, bool extrude);
    // Trace to SVG's "Save and extrude": a procedural object in the scene that
    // reads the drawing (main: the Extruded SVG preset, the Procedural window
    // shown). Returns what the status line says. Unset: no such button.
    std::function<std::string(const std::string& svgPath)> extrudeSvg;
    void selectPicture(int i) { if (i >= 0 && i < int(m_views.size())) { m_cur = i; m_selectTab = i; } }

    // Image > Upscale (AI), on the current picture (ImageUpscale.cpp): the
    // dialog, its choices as its controls set them, and its Upscale button.
    void startUpscale() { if (View* v = cur()) openUpscale(*v); }
    bool upscaleOpen() const { return m_pane == Pane::Upscale; }
    bool upscaling() const { return m_upJob != nullptr; }
    // A network by its key: "photo", "drawing", "fast", "file:<path>", "comfy:<name>".
    void setUpscaleModel(const std::string& key) { m_upModel = key; }
    void setUpscale(float scale, float grain, int wrap = 0) { m_upScale = scale; m_upGrain = grain; m_upWrap = wrap; }
    void runUpscale() { if (View* v = cur()) upscaleStart(*v); }
    const std::string& upscaleMessage() const { return m_upMsg; }
    // Where the shipped networks are (beside the program: upscale/).
    std::string upscaleDir = "upscale";

    // The "New image from prompt" window (ImagePrompt.cpp).
    void openPrompt() { m_promptShow = true; m_promptFocus = true; }
    bool promptOpen() const { return m_promptShow; }
    void setPromptAsLayer(bool on) { m_promptAsLayer = on; }
    // What its Generate button does, with this prompt (imagepanelcheck).
    void generate(const std::string& prompt);
    bool generating() const { return m_job != nullptr; }
    const std::string& promptMessage() const { return m_promptMsg; }
    int  pictureCount() const { return int(m_views.size()); }

private:
    struct View {
        img::Document              doc;
        fitzel::rhi::TextureHandle tex;          // the picture as seen
        std::uint32_t              shape = 0;    // doc.shapeVersion() the texture was made for
        std::vector<std::uint8_t>  comp;         // CPU copy of it
        float                      zoom = 1.0f;
        ImVec2                     pan{0.0f, 0.0f};
        bool                       fitPending = true;
        std::uint32_t              selVer = 0;   // the selection the outline was traced for
        std::vector<ImVec4>        outline;      // its edges, image pixels (x0, y0, x1, y1)
        bool                       outlineBox = false;  // too many edges: the bounds instead
        int                        id = 0;
        bool                       closeArmed = false;
        // The Layers panel's pictures, one small texture per layer (and per mask).
        std::vector<fitzel::rhi::TextureHandle> thumbs, maskThumbs;
        std::uint32_t              thumbVer = 0;
        double                     thumbTime = -1.0;
        int                        thumbW = 0, thumbH = 0;
        bool                       hasLastPaint = false;   // Shift+click paints a line from here
        ImVec2                     lastPaint{0, 0};
        // Alt+click a mask: the canvas shows the active layer's mask in grey.
        bool                       showMask = false, maskShown = false;
        int                        maskShownLayer = -1;
        // Where Save in assets offers to put a picture that is no file yet
        // (project-relative; a normal map goes beside its texture).
        std::string                assetDir;
    };
    enum class Pane { None, Filter, Curves, Resize, Canvas, New, Modify, Fill, Stroke, Style, ColorRange, SaveAsset, NormalMap,
                      Material, Trace, Upscale };

    View* cur() { return m_cur >= 0 && m_cur < int(m_views.size()) ? m_views[std::size_t(m_cur)].get() : nullptr; }
    std::string projectDir() const;
    std::string startDir() const;
    void scanImages();

    // --- window parts (ImageEditPanel.cpp)
    void menuBar();
    void welcome();
    void optionsBar(View& v);
    void toolBar();
    void fgBg();
    void colorPanel();
    void swatchesPanel();
    void layersPanel(View& v);
    void historyPanel(View& v);
    void dialog(View* v);
    void filterDialog(View& v);
    void curvesDialog(View& v);
    void styleDialog(View& v);
    void colorRangePanel(View& v);              // in the right column, so the canvas stays clickable
    void statusLine(View& v);
    void shortcuts(View* v);
    void colorPopup(const char* id, img::Color& c, const char* title);
    void updateThumbs(View& v);
    const char* toolHint() const;

    // --- actions
    void openDialog();
    void placeDialog(View& v);
    bool save(View& v, bool as);
    bool saveTo(View& v, const std::string& path);
    // Save in assets: into the open project's folders, named, without a file dialog.
    void openSaveAsset(View& v);
    bool saveInAssets(View& v);
    std::string assetPath() const;               // where it would go ("" = no name or no project)
    std::vector<std::string> assetFolders() const;
    std::string assetDirFor(const View& v) const;
    void nameAndFolder(const char* ext);
    // Generate normal map: a new tab, rewritten live while its dialog is open.
    void openNormalMap(View& v);
    void updateNormalMap();
    void endNormalMap(bool keep);
    void normalMapDialog();
    // Build material from layers: the dialog, and the build.
    void openMaterial(View& v);
    void materialDialog(View& v, bool& ok, bool& cancel, bool enter, bool esc);
    bool buildMaterial(View& v);
    // Trace to SVG: the picture as it looked when the dialog opened, traced.
    void openTrace(View& v);
    void updateTrace();
    void pollTrace();
    void endTrace();
    void traceDialog(View& v, bool& close);
    bool traceSaveDialog(View& v, bool extrude);
    void revert(View& v);
    void requestClose(int index);
    void closeView(int index);
    void copy(View& v, bool merged, bool cut);
    void paste(View* v, bool asNew);
    void openFilter(View& v, img::Filter f);
    void openCurves(View& v);
    void applyCurvesPreview(View& v);
    void repeatFilter(View& v);
    void closePane(View& v, bool apply);
    void rememberColor(const img::Color& c);
    void selectLayer(View& v, int i);
    void openStyle(View& v, int fx);
    void openColorRange(View& v);
    void applyColorRange(View& v);
    void rangeSample(View& v, ImVec2 p, int mode);   // mode 0 pick, 1 add, 2 take away
    void updateRangePreview(View& v, int w, int h);
    void addMask(View& v, bool hide);           // the mask button: from the selection if there is one

    // --- Upscale (AI) (ImageUpscale.cpp)
    struct UpModel {
        std::string key, label, tip;          // key: see setUpscaleModel
        std::string path, twin;               // a file (and the twin blended in by Denoise)
        std::string comfy;                    // a ComfyUI model's name
        upscale::Info info;                   // what the file is (ok: it runs here)
    };
    void openUpscale(View& v);
    void upscaleDialog(View& v, bool& close, bool enter, bool esc);
    void scanUpscaleModels();
    const UpModel* upscaleModel() const;
    int  upscaleFactor() const;               // the chosen network's own factor (4 when unknown)
    void upscaleStart(View& v);
    void upscalePoll(View& v);
    void loadUpscaleSettings();
    void saveUpscaleSettings() const;

    // --- New image from prompt (ImagePrompt.cpp)
    void promptWindow();
    void promptServer();
    void promptWorkflow();
    void takeGenerated();
    void showPreview(const std::vector<std::uint8_t>& px, int w, int h);
    const comfy::Workflow& workflow();

    // --- the canvas (ImageCanvas.cpp)
    void canvas(View& v);
    void upload(View& v);
    void traceOutline(View& v);
    void drawOverlay(View& v, ImDrawList* dl, ImVec2 origin, ImVec2 mouseImg, bool hovered);
    void pointerDown(View& v, ImVec2 p, ImVec2 screen, bool right);
    void pointerDrag(View& v, ImVec2 p, ImVec2 screen);
    void pointerUp(View& v, ImVec2 p, ImVec2 screen);
    void doubleClick(View& v, ImVec2 p);
    void finishAnchor(View& v, ImVec2 p);
    void cancelGesture(View& v);
    void startAnchor(View& v, ImVec2 p, ImVec2 screen);
    img::SelOp gestureOp() const;           // the selection mode, Shift / Alt included
    ImVec2 snapped(ImVec2 p) const;
    ImVec2 constrained(ImVec2 a, ImVec2 p, bool box) const;
    void fit(View& v, ImVec2 size);
    void zoomAt(View& v, float factor, ImVec2 screen);
    void textUpdate(View& v);
    void textEnd(bool keep);
    float textPad() const;
    // Polygonal / freehand lasso.
    void lassoClose(View& v);
    void lassoCancel();
    // Crop tool.
    void cropCommit(View& v);
    void cropCancel();
    // Free transform (Ctrl+T).
    void startTransform(View& v);
    void transformCommit(View& v);
    void transformCancel(View& v);
    void transformApply(View& v);
    void transformCorners(ImVec2 out[4]) const;   // image space, clockwise from top left
    int  transformHit(View& v, ImVec2 screen) const;
    void nudge(View& v, int dx, int dy);

    Deps m_d;
    std::vector<std::unique_ptr<View>> m_views;
    int  m_cur = -1, m_nextId = 1, m_selectTab = -1;
    std::vector<fitzel::rhi::TextureHandle> m_retired;   // textures to free once the frame that drew them is done
    fitzel::rhi::TextureHandle m_checker;

    Tool        m_tool = Tool::Brush;
    img::Color  m_fg{0.0f, 0.0f, 0.0f, 1.0f}, m_bg{1.0f, 1.0f, 1.0f, 1.0f};
    std::vector<img::Color> m_recent;
    img::Brush  m_brush;
    float       m_retouch = 0.5f;             // strength of Blur / Sharpen / Dodge / Burn / Sponge
    float       m_stabilize = 14.0f;          // screen pixels of string
    bool        m_lineMode = false;
    bool        m_ellipse = false;            // the marquee's shape
    bool        m_polyLasso = false;
    int         m_sharpen = 0;                // the Blur tool: 0 blur, 1 sharpen
    int         m_tone = 0;                   // the Dodge tool: 0 dodge, 1 burn, 2 sponge, 3 saturate
    img::SelOp  m_selOp = img::SelOp::Replace;
    float       m_tolerance = 0.12f;
    bool        m_contiguous = true, m_sampleMerged = false;
    float       m_fillOpacity = 1.0f;
    bool        m_radial = false, m_reverse = false;
    int         m_shape = 1;                  // img::Stroke::Shape
    float       m_lineWidth = 4.0f;
    bool        m_constrain = false;
    bool        m_autoSelect = false;         // Move: take the layer under the pointer
    int         m_snap = 1;                   // grid for selections, shapes, text, moves (px)
    int         m_nudge = 1;
    bool        m_pixelGrid = true, m_tilePreview = false, m_showEdges = true;

    // gestures in progress
    img::Stroke m_stroke;
    bool   m_painting = false;
    ImVec2 m_lazy{0, 0};
    bool   m_anchorOn = false, m_anchorEdit = false, m_anchorHeld = false;
    ImVec2 m_anchor{0, 0}, m_pressScreen{0, 0}, m_lastQ{0, 0};
    img::SelOp m_anchorOp = img::SelOp::Replace;
    ImVec2 m_center{0, 0};                    // the canvas middle on screen (zoom buttons)
    bool   m_lineHas = false;
    ImVec2 m_lineLast{0, 0};
    bool   m_moving = false;
    ImVec2 m_moveStart{0, 0};
    int    m_moveDx = 0, m_moveDy = 0;
    bool   m_panning = false;
    bool   m_cloneHasSrc = false, m_clonePick = true, m_cloneAligned = false;
    ImVec2 m_cloneSrc{0, 0}, m_cloneOff{0, 0};
    // Dragging the marquee itself (a press inside the selection with a select tool).
    bool   m_selPending = false, m_selMoving = false;
    ImVec2 m_selPress{0, 0}, m_selPressScreen{0, 0};
    std::shared_ptr<img::Mask> m_selBase;

    struct Lasso {
        bool on = false, dragging = false;
        int viewId = -1;
        std::vector<ImVec2> pts;
        img::SelOp op = img::SelOp::Replace;
    } m_lasso;

    struct Crop {
        bool on = false;
        int viewId = -1;
        float x0 = 0, y0 = 0, x1 = 0, y1 = 0;
        int drag = -1;                        // handle 0..7, 8 = the whole box
        float sx0 = 0, sy0 = 0, sx1 = 0, sy1 = 0;
        ImVec2 press{0, 0};
    } m_crop;

    struct XformState {
        bool on = false;
        int viewId = -1;
        img::Xform xf, start;
        img::Rect src;
        int drag = -1;                        // handle 0..7, 8 = move, 9 = turn
        ImVec2 press{0, 0};
        float pressAngle = 0.0f;
        bool keepAspect = false;
        bool dirty = false;
    } m_xf;

    struct TextSession {
        bool   on = false;
        int    viewId = -1, layer = -1, layers = 0;
        ImVec2 pos{0, 0};
        bool   dirty = false;
        img::Color color;
    } m_text;
    char        m_textBuf[2048] = {};
    std::string m_font;                       // path; "" = the first sans we find
    std::string m_fontName = "Arial";
    float       m_textSize = 48.0f;
    char        m_fontSearch[64] = {};
    bool        m_focusText = false;

    Pane        m_pane = Pane::None;
    bool        m_paneOpened = false;         // the dialog's popup was opened
    img::Filter m_filter = img::Filter::Blur;
    float       m_fp[3] = {0, 0, 0};
    bool        m_preview = true;
    std::uint32_t m_seed = 1;
    bool        m_hasLastFilter = false;
    img::Filter m_lastFilter = img::Filter::Blur;
    float       m_lastFp[3] = {0, 0, 0};
    int         m_newW = 1024, m_newH = 1024, m_newFill = 0;
    int         m_resW = 0, m_resH = 0, m_ancX = 1, m_ancY = 1;
    bool        m_keepAspect = true;
    img::SelModify m_modOp = img::SelModify::Feather;
    float       m_modR = 4.0f;
    int         m_fillWhat = 0;               // Edit > Fill: 0 fg, 1 bg, 2 black, 3 50 % grey, 4 white
    float       m_fillDlgOpacity = 1.0f;
    float       m_strokeW = 4.0f;
    int         m_strokeWhere = 1;
    char        m_assetName[128] = {};       // Save in assets: the name, the folder (project-relative), the format
    std::string m_assetDir = "textures";
    int         m_assetFmt = 0;
    bool        m_assetFocus = false;
    std::string m_saveNote;                   // the last save's word about another tab of the same file
    // Generate normal map: the tab it writes (View::id), the picture it reads, how.
    int         m_nmView = -1;
    img::Pixels m_nmSrc;
    int         m_nmW = 0, m_nmH = 0;
    img::NormalMapOptions m_nm;
    float       m_matHeight = 6.0f;           // Build material: a Height layer's strength as a normal map
    // Trace to SVG: the tab (View::id), the picture it reads, how, what came out;
    // the worker after the picture, so it is waited for before that goes.
    int         m_traceView = -1;
    img::Pixels m_traceSrc;
    int         m_traceW = 0, m_traceH = 0;
    imgtrace::Options m_trace;
    imgtrace::Result  m_traceRes;
    std::future<imgtrace::Result> m_traceJob;
    bool        m_traceAgain = false;         // the settings moved while the worker was busy
    // Upscale (AI): the networks to choose from, the choice, the job running
    // and the picture (View::id) it runs on; ComfyUI's list once asked for.
    std::vector<UpModel> m_upModels;
    std::string m_upModel = "photo";
    float       m_upScale = 4.0f, m_upGrain = 0.5f, m_upDenoise = 0.5f;
    int         m_upWrap = 0;                 // upscale::Wrap: 0 auto, 1 on, 2 off
    std::vector<std::string> m_upFolders;     // where else networks are looked for
    bool        m_upLoaded = false;
    std::unique_ptr<upscale::Job> m_upJob;
    int         m_upView = -1;
    std::uint32_t m_upShape = 0;              // the picture's shapeVersion when it started
    std::shared_ptr<comfy::Job> m_upComfyList;
    std::vector<std::string> m_upComfyNames;
    std::string m_upMsg;                      // the last word: an error, or what was done
    std::string m_upSees;                     // what Auto tiling sees in the picture
    // Curves: points per channel (0 = RGB, then R, G, B), the one picked, the histogram.
    std::vector<std::pair<float, float>> m_curve[4];
    int         m_curveCh = 0, m_curveSel = -1, m_curveDrag = -1;
    std::uint32_t m_hist[4][256] = {};
    // Layer style: the layer, the effect on the right (-1 = blending options), the
    // style being edited (shown live) and what it was, for Cancel.
    int             m_styleLayer = -1, m_styleFx = -1;
    img::LayerStyle m_styleEdit, m_styleOrig, m_styleClip;
    float           m_styleFill = 1.0f, m_styleFillOrig = 1.0f;
    bool            m_hasStyleClip = false;
    // Color range: what is picked, how a click picks, the picture it picks from.
    img::ColorRange m_range;
    img::SelOp      m_rangeOp = img::SelOp::Replace;
    int             m_rangePick = 0;
    bool            m_rangeMerged = true, m_rangeShowImage = false;
    img::Pixels     m_rangeSrc;
    fitzel::rhi::TextureHandle m_rangeTex;
    std::uint32_t   m_rangeTexVer = 0;
    bool            m_rangeTexImage = false;

    img::Clip     m_clip;
    std::uint32_t m_clipSeq = 0;              // the OS clipboard's number right after our own copy

    std::vector<std::string> m_images;        // the project's pictures
    std::string m_scannedFor = "\x01";
    char        m_search[64] = {};
    char        m_layerName[128] = {};
    int         m_renaming = -1;              // the layer being renamed in place
    bool        m_renameFocus = false;
    std::string m_lastDir;
    std::string m_hoverInfo;                  // the status line's pointer part

    float m_firstW = 1300.0f, m_firstH = 860.0f;
    int   m_focusFrame = -10;

    // New image from prompt: the window, the generation under way and where
    // its pictures go, the server's preview of it.
    bool        m_promptShow = false, m_promptFocus = false, m_promptInit = false;
    ImVec2      m_winPos{0, 0}, m_winSize{0, 0};   // the editor window, for placing the prompt window beside it
    char        m_promptBuf[4096] = {};
    char        m_urlBuf[256] = {};
    char        m_startBuf[512] = {};
    bool        m_promptAsLayer = false;
    std::shared_ptr<comfy::Job>      m_job, m_probe;
    std::string m_jobPrompt;                  // what it was asked for: names the pictures
    int         m_jobTarget = -1;             // the picture (View::id) its layers go to; -1 = new tabs
    std::shared_ptr<comfy::Workflow> m_workflow;
    std::string m_workflowFor = "\x01";       // the settings' workflow it was loaded for
    std::string m_workflowErr;
    std::string m_promptMsg;                  // the last outcome, said in the window
    bool        m_promptFailed = false;
    std::string m_probeMsg;                   // what Test found out about the server
    bool        m_probeFailed = false;
    long long   m_lastSeed = -1;              // the seed of the last pictures made
    fitzel::rhi::TextureHandle m_previewTex;
    int         m_previewW = 0, m_previewH = 0;
    std::uint32_t m_previewVer = 0;
};

} // namespace imageui
