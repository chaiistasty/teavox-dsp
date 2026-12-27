#include "TealyCharacter.h"
#import <AppKit/AppKit.h>
#import <SceneKit/SceneKit.h>
#include <cmath>

#import <objc/runtime.h>
namespace {
struct SceneState {
    SCNNode *cup;
    SCNNode *mouth;
    SCNNode *smile;
    SCNNode *eyeLeft;
    SCNNode *eyeRight;
    std::function<void(const juce::String &)> command;
    NSPoint dragStart{}, windowStart{};
    bool desktop = false;
};
char sceneContextKey;
SceneState &sceneState(id view) {
    return *static_cast<SceneState *>(
        [(NSValue *)objc_getAssociatedObject(view, &sceneContextKey) pointerValue]);
}
BOOL transparentScene(id, SEL) {
    return NO;
}
void sceneMouseDown(id view, SEL, NSEvent *) {
    auto &state = sceneState(view);
    if (state.desktop) {
        state.dragStart = NSEvent.mouseLocation;
        state.windowStart = [(SCNView *)view window].frame.origin;
    }
}
void sceneMouseDragged(id view, SEL, NSEvent *) {
    auto &state = sceneState(view);
    if (!state.desktop)
        return;
    NSWindow *window = [(SCNView *)view window];
    const NSPoint point = NSEvent.mouseLocation;
    NSRect frame = window.frame;
    frame.origin = NSMakePoint(state.windowStart.x + point.x - state.dragStart.x,
                               state.windowStart.y + point.y - state.dragStart.y);
    NSScreen *screen = window.screen ?: NSScreen.mainScreen;
    for (NSScreen *candidate in NSScreen.screens)
        if (NSPointInRect(point, candidate.frame)) {
            screen = candidate;
            break;
        }
    const NSRect area = screen.visibleFrame;
    frame.origin.x = MAX(NSMinX(area), MIN(NSMaxX(area) - frame.size.width, frame.origin.x));
    frame.origin.y = MAX(NSMinY(area), MIN(NSMaxY(area) - frame.size.height, frame.origin.y));
    [window setFrameOrigin:frame.origin];
}
void sceneChoose(id view, SEL, NSMenuItem *item) {
    auto &state = sceneState(view);
    if (state.command)
        state.command(juce::String::fromUTF8([(NSString *)item.representedObject UTF8String]));
}
void sceneContextMenu(id view, SEL, NSEvent *event) {
    if (!sceneState(view).desktop)
        return;
    NSMenu *menu = [[NSMenu alloc] initWithTitle:@"Tealy"];
    const NSArray *names = @[
        @"Talk to Tealy", @"Type a request", @"More reverb", @"Less reverb", @"Warm and intimate",
        @"Wider vocal", @"Undo last adjustment", @"Hide Tealy"
    ];
    const NSArray *requests = @[
        @"voice", @"text", @"increase reverb by 10%", @"decrease reverb by 10%", @"warm intimate vocal",
        @"increase reverb stereo width by 20%", @"undo", @"hide"
    ];
    for (NSUInteger i = 0; i < names.count; ++i) {
        NSMenuItem *item = [[NSMenuItem alloc] initWithTitle:names[i]
                                                      action:NSSelectorFromString(@"chooseTealy:")
                                               keyEquivalent:@""];
        item.target = view;
        item.representedObject = requests[i];
        [menu addItem:item];
    }
    [NSMenu popUpContextMenu:menu withEvent:event forView:(SCNView *)view];
}
Class sceneViewClass() {
    static Class cls = [] {
        const auto name = "TealyScene_" + juce::Uuid().toString().removeCharacters("-");
        Class c = objc_allocateClassPair([SCNView class], name.toRawUTF8(), 0);
        if (!c)
            return Class(Nil);
        class_addMethod(c, @selector(isOpaque), reinterpret_cast<IMP>(transparentScene), "B@:");
        class_addMethod(c, @selector(mouseDown:), reinterpret_cast<IMP>(sceneMouseDown), "v@:@");
        class_addMethod(c, @selector(mouseDragged:), reinterpret_cast<IMP>(sceneMouseDragged), "v@:@");
        class_addMethod(c, @selector(rightMouseDown:), reinterpret_cast<IMP>(sceneContextMenu), "v@:@");
        class_addMethod(c, NSSelectorFromString(@"chooseTealy:"), reinterpret_cast<IMP>(sceneChoose),
                        "v@:@");
        objc_registerClassPair(c);
        return c;
    }();
    return cls;
}
} // namespace

namespace tea {
namespace {
SCNMaterial *material(NSColor *colour, CGFloat metal = 0, CGFloat rough = .4) {
    SCNMaterial *m = [SCNMaterial material];
    m.diffuse.contents = colour;
    m.metalness.contents = @(metal);
    m.roughness.contents = @(rough);
    m.lightingModelName = SCNLightingModelPhysicallyBased;
    return m;
}
NSColor *colour(float r, float g, float b) {
    return [NSColor colorWithSRGBRed:r green:g blue:b alpha:1];
}
SCNNode *node(SCNGeometry *geometry, SCNMaterial *mat, SCNVector3 at, SCNNode *parent) {
    geometry.firstMaterial = mat;
    SCNNode *n = [SCNNode nodeWithGeometry:geometry];
    n.position = at;
    [parent addChildNode:n];
    return n;
}
SCNView *makeView(SceneState *state) {
    SCNView *view =
        [[sceneViewClass() alloc] initWithFrame:NSMakeRect(0, 0, 240, 230)
                                        options:@{
                                            SCNPreferredRenderingAPIKey : @(SCNRenderingAPIMetal)
                                        }];
    objc_setAssociatedObject(view, &sceneContextKey, [NSValue valueWithPointer:state],
                             OBJC_ASSOCIATION_RETAIN_NONATOMIC);
    view.scene = [SCNScene scene];
    view.backgroundColor = NSColor.clearColor;
    view.rendersContinuously = NO;
    view.preferredFramesPerSecond = 24;
    view.antialiasingMode = SCNAntialiasingModeMultisampling2X;
    SCNNode *root = view.scene.rootNode;
    sceneState(view).cup = [SCNNode node];
    [root addChildNode:sceneState(view).cup];
    SCNMaterial *shell = material(colour(.30, .39, .16), .13, .3);
    SCNMaterial *trim = material(colour(.13, .18, .12), .75, .24);
    SCNCylinder *body = [SCNCylinder cylinderWithRadius:.86 height:1.32];
    body.radialSegmentCount = 32;
    node(body, shell, SCNVector3Make(0, .12, 0), sceneState(view).cup);
    SCNTorus *rim = [SCNTorus torusWithRingRadius:.81 pipeRadius:.08];
    rim.ringSegmentCount = 32;
    rim.pipeSegmentCount = 8;
    node(rim, trim, SCNVector3Make(0, .79, 0), sceneState(view).cup);
    SCNCylinder *tea = [SCNCylinder cylinderWithRadius:.74 height:.025];
    tea.radialSegmentCount = 32;
    node(tea, material(colour(.23, .15, .055), .2, .12), SCNVector3Make(0, .77, 0),
         sceneState(view).cup);
    SCNTorus *handle = [SCNTorus torusWithRingRadius:.36 pipeRadius:.12];
    handle.ringSegmentCount = 24;
    handle.pipeSegmentCount = 8;
    SCNNode *h = node(handle, shell, SCNVector3Make(.92, .12, 0), sceneState(view).cup);
    h.eulerAngles = SCNVector3Make(M_PI_2, 0, 0);
    SCNBox *screen = [SCNBox boxWithWidth:1.26 height:.76 length:.16 chamferRadius:.08];
    node(screen, material(colour(.025, .055, .035), .2, .35), SCNVector3Make(0, .12, .84),
         sceneState(view).cup);
    SCNMaterial *phosphor = material(colour(.72, .95, .42), .1, .4);
    phosphor.emission.contents = colour(.15, .30, .055);
    for (int i = 0; i < 2; i++) {
        SCNSphere *eye = [SCNSphere sphereWithRadius:.085];
        eye.segmentCount = 12;
        SCNNode *e =
            node(eye, phosphor, SCNVector3Make(i == 0 ? -.28 : .28, .28, 1.0), sceneState(view).cup);
        e.scale = SCNVector3Make(.85, 1.35, .6);
        if (i == 0)
            sceneState(view).eyeLeft = e;
        else
            sceneState(view).eyeRight = e;
    }
    SCNSphere *mouth = [SCNSphere sphereWithRadius:.16];
    mouth.segmentCount = 16;
    sceneState(view).mouth = node(mouth, phosphor, SCNVector3Make(0, -.05, 1.0), sceneState(view).cup);
    sceneState(view).mouth.scale = SCNVector3Make(1.1, .12, .25);
    NSBezierPath *smile = [NSBezierPath bezierPath];
    [smile moveToPoint:NSMakePoint(-.18, .06)];
    [smile curveToPoint:NSMakePoint(.18, .06)
          controlPoint1:NSMakePoint(-.08, -.14)
          controlPoint2:NSMakePoint(.08, -.14)];
    [smile curveToPoint:NSMakePoint(-.18, .06)
          controlPoint1:NSMakePoint(.08, -.03)
          controlPoint2:NSMakePoint(-.08, -.03)];
    [smile closePath];
    sceneState(view).smile = node([SCNShape shapeWithPath:smile extrusionDepth:.018], phosphor,
                                  SCNVector3Make(0, -.025, 1.0), sceneState(view).cup);
    SCNSphere *leaf = [SCNSphere sphereWithRadius:.28];
    leaf.segmentCount = 12;
    SCNNode *l = node(leaf, material(colour(.28, .50, .08), .1, .5), SCNVector3Make(.1, 1.07, -.1),
                      sceneState(view).cup);
    l.scale = SCNVector3Make(.65, 1.4, .15);
    l.eulerAngles = SCNVector3Make(-.1, 0, -.5);
    SCNNode *camera = [SCNNode node];
    camera.camera = [SCNCamera camera];
    camera.position = SCNVector3Make(0, 1.55, 5.7);
    [camera lookAt:SCNVector3Make(.13, .32, 0)];
    camera.camera.fieldOfView = 36;
    [root addChildNode:camera];
    SCNNode *key = [SCNNode node];
    key.light = [SCNLight light];
    key.light.type = SCNLightTypeOmni;
    key.light.intensity = 650;
    key.position = SCNVector3Make(-3, 5, 4);
    [root addChildNode:key];
    SCNNode *fill = [SCNNode node];
    fill.light = [SCNLight light];
    fill.light.type = SCNLightTypeAmbient;
    fill.light.intensity = 280;
    fill.light.color = colour(.74, .83, .67);
    [root addChildNode:fill];
    return view;
}
void updateView(SCNView *view, const juce::String &state, float level) {
    if (!view)
        return;
    const bool reduce = NSWorkspace.sharedWorkspace.accessibilityDisplayShouldReduceMotion;
    const auto time = juce::Time::getMillisecondCounterHiRes() / 1000.;
    [SCNTransaction begin];
    SCNTransaction.animationDuration = reduce ? 0 : .07;
    const bool speaking = state == "speaking" && level > .015f;
    sceneState(view).mouth.hidden = !speaking;
    sceneState(view).smile.hidden = speaking;
    sceneState(view).mouth.scale =
        SCNVector3Make(state == "speaking" ? .82 : 1.1, tealyMouthOpening(state, level), .25);
    const float blink = !reduce && std::fmod(time, 4.8) < .13 ? .12f : 1.35f;
    sceneState(view).eyeLeft.scale = sceneState(view).eyeRight.scale = SCNVector3Make(.85, blink, .6);
    sceneState(view).cup.eulerAngles =
        SCNVector3Make(0, reduce ? -.12 : float(-.12 + std::sin(time * .8) * .065), 0);
    sceneState(view).cup.position =
        SCNVector3Make(0, reduce ? 0 : float(std::sin(time * 1.6) * .025), 0);
    [SCNTransaction commit];
    view.needsDisplay = YES;
}
class NativeCharacter final : public TealyCharacter {
  public:
    NativeCharacter() {
        view = makeView(&state);
        addAndMakeVisible(host);
        host.setView((__bridge void *)view);
        setName("Tealy 3D tea companion");
    }
    ~NativeCharacter() override {
        host.setView(nullptr);
        view = nil;
    }
    void resized() override { host.setBounds(getLocalBounds()); }
    void update(const juce::String &state, float level) override { updateView(view, state, level); }

  private:
    SceneState state;
    juce::NSViewComponent host;
    SCNView *view;
};
} // namespace
std::unique_ptr<TealyCharacter> makeTealyCharacter() {
    return std::make_unique<NativeCharacter>();
}
struct TealyDesktopPet::Impl {
    SceneState state;
    NSPanel *panel;
    SCNView *view;
    explicit Impl(std::function<void(const juce::String &)> callback) {
        view = makeView(&state);
        state.desktop = true;
        state.command = std::move(callback);
        const NSRect screen = NSScreen.mainScreen.visibleFrame;
        panel = [[NSPanel alloc]
            initWithContentRect:NSMakeRect(NSMaxX(screen) - 260, NSMinY(screen) + 35, 240, 230)
                      styleMask:NSWindowStyleMaskBorderless | NSWindowStyleMaskNonactivatingPanel
                        backing:NSBackingStoreBuffered
                          defer:NO];
        panel.opaque = NO;
        panel.backgroundColor = NSColor.clearColor;
        panel.hasShadow = NO;
        panel.level = NSFloatingWindowLevel;
        panel.hidesOnDeactivate = NO;
        panel.collectionBehavior =
            NSWindowCollectionBehaviorCanJoinAllSpaces | NSWindowCollectionBehaviorFullScreenAuxiliary;
        panel.contentView = view;
        panel.accessibilityLabel =
            @"Tealy desktop companion. Drag to move. Right-click for vocal controls.";
    }
    ~Impl() {
        state.command = {};
        [panel orderOut:nil];
        panel.contentView = nil;
        panel = nil;
        view = nil;
    }
};
TealyDesktopPet::TealyDesktopPet(std::function<void(const juce::String &)> callback)
    : impl(std::make_unique<Impl>(std::move(callback))) {}
TealyDesktopPet::~TealyDesktopPet() = default;
void TealyDesktopPet::show(bool visible) {
    if (visible)
        [impl->panel orderFrontRegardless];
    else
        [impl->panel orderOut:nil];
}
bool TealyDesktopPet::isVisible() const {
    return impl->panel.visible;
}
void TealyDesktopPet::update(const juce::String &state, float level) {
    if (isVisible())
        updateView(impl->view, state, level);
}
} // namespace tea
