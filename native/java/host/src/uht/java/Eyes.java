// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

package uht.java;

import java.io.PrintWriter;
import java.io.StringWriter;
import java.lang.reflect.Constructor;
import java.lang.reflect.Field;
import java.lang.reflect.InvocationTargetException;
import java.lang.reflect.Method;
import java.util.ArrayList;
import java.util.Collection;
import java.util.List;
import java.util.Optional;

import com.cameraunlock.core.bytecode.Patch;

/**
 * Minecraft's world drawn once for each eye of a frame, for 3D and for a player inside it with a VR headset on. The game
 * has read all it draws of a frame before GameRenderer.render, so renderLevel is called once for each eye there:
 * what it was to draw is the same, and what it steps on the way (sections compiled, buffers sent, what is hidden found)
 * runs in one of them. The HUD is drawn once, over nothing. The names are those of 26.3 and 26.4.
 *
 * Everything here is the render thread's, but for the constructor. None of it is in the game until the player has 3D or
 * VR on.
 */
final class Eyes {
    static final int FIRST_SITE = 100;
    static final int RENDER = 102;
    private static final int UPDATE = 100, FRUSTUM = 101, LEVEL = 103, OUTLINE = 104, POST = 105, RENDERED = 106;
    private static final int BOB_HURT = 107, BOB_VIEW = 108, HAND = 109, HAND_DRAWN = 110, BLUR = 111;
    private static final int COMPILE = 112, UPLOAD = 113, HIDDEN = 114, GIZMOS = 115, SURFACE = 116, SPYGLASS = 117;

    // As the native side (eyes.h Mode) has them, and the headset up with nothing to stand in.
    private static final int OFF = 0, DEEP = 2, HEADSET = 3, HEADSET_FLAT = 4;

    // Host.eyesStand's slots after those Host.frame has too (host.cpp StandOut).
    private static final int WIDTH = 10, HEIGHT = 11, GLASS_SIZE = 12, GLASS_LENS = 13, EYES = 14;
    static final int EYE_COUNT = 11;
    // What is seen through a spyglass is drawn as from a third eye, where the player's own is without the headset.
    private static final int GLASS = 2, GLASS_EYE = EYES + GLASS * EYE_COUNT;
    static final int STAND_COUNT = GLASS_EYE + EYE_COUNT;

    // Host.eyesTake's slots (host.cpp TakeIn, WorkOut).
    private static final int IN_INSTANCE = 0, IN_CARD = 1, IN_DEVICE = 2, IN_FAMILY = 3, IN_EYES = 4, IN_SCREEN = 8, IN_WINDOW = 11, IN_GLASS = 14, IN_COUNT = 17;
    private static final int WORK_COMMANDS = 0, WORK_WAITS = 1, WORK_WAITS_FOR = 2, WORK_SIGNALS = 3, WORK_SIGNALS_WITH = 4, WORK_COUNT = 5;
    // VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT
    private static final long EVERY_STAGE = 0x10000L;

    // No limit, by the game's own number for it.
    private static final int UNLIMITED = 260;
    private static final double NEAR = 0.05;
    // The frustum is this much wider than what the eyes see, and is gone by again when they see that much more, or the view
    // has turned a degree.
    private static final double WIDER = 1.05;
    private static final double TURNED = 1 + 2 * Math.cos(Math.toRadians(1));

    private final Method update, prepareFrustum, render, renderLevel, blitOutline, postEffects, bobHurt, bobView, hand, blur, spyglass;
    private final Method compile, upload, hidden, gizmos, renderFrame, configure;
    private final Method viewRotation, cameraFov, cameraAt, setFrustumAt;
    private final Field cullFrustum, capturedFrustum, cameraFar, extractor, culledAt;
    private final Constructor<?> newFrustum, newMatrix, newVec4;
    private final Method matrixGet, matrixSet, matrixPerspective;
    private final Paths.Path renderer, levelRenderer, scoping, fovSetting;
    private final Field mainTarget, hudTarget, outlineTarget, gameState, globals, hudProjection, client;
    private final Method projectionMatrix;
    private final Field levelState, options, window, limit;
    private final Field windowWidth, windowHeight, effectScale, glint, blurriness, filtering;
    private final Object rgss;
    private final Method updateGlobals;
    private final Field camera, entities, blockEntities, breaking, newSky, newSampler, compiledCallback, gameTime, worldPartial;
    private final Field cameraPos, cameraProjection;
    private final Field[] contents;
    private final Field targetWidth, targetHeight, colorFormat, depthFormat, colorTexture, colorView, depthTexture, depthView;
    private final Constructor<?> newTarget;
    private final Method resizeTarget, destroyTarget, blend;
    private final Constructor<?> newProjectionBuffer;
    private final Method projectionBuffer, setProjection;
    private final Object perspective;
    private final Method device, commandEncoder, clearColor;
    private final Class<?> vulkanDevice, vulkanTexture;
    private final Field backend;
    private final Method encoderBackend, endCommands, newSubmission, sendSubmission, execute, signal, await, vkDevice, queue, family, image, address, card, instance;
    private final Constructor<?> newCommands;
    private final Object rgba8;
    private final Field surface, reconfigure, submission;
    private final Class<?> surfaceTrouble;
    private final Field gameMode, hitResult, gui, hud;
    private final Method playerMode, spectatorCrosshair;
    private final Object spectator;
    private final Method presentModes, vsyncMode, configuration, configurationWidth, configurationHeight;
    private final Constructor<?> newConfiguration;
    private final Field vx, vy, vz;

    private int mode = OFF;
    // The eye that renderLevel is drawing, or -1 outside our own calls of it, and how many there are.
    private int eye = -1;
    private int count = 2;
    // The player is inside this frame.
    private boolean stands;
    // The eyes of this frame are drawn.
    private boolean drew;
    // Between the start of GameRenderer.render and its end. The game draws the level outside it for a panorama.
    private boolean rendering;
    private boolean unsynced;
    // It is over: `letGo` once the native side has been told, and `stopped` if no more hooks come.
    private boolean failed, letGo, stopped;
    // What went wrong while the game drew an eye, for drawAll.
    private Throwable trouble;
    // What the game last culled by: the view's rotation, and how far it reached.
    private float[] culledBy;
    private double culledAcross, culledTall;
    final double[] standing = new double[STAND_COUNT];
    private double handX, handY, handZ;

    private Object rendererNow;
    private Object[] mainContents;
    private final Target[] eyes = {new Target("HeadStart left eye"), new Target("HeadStart right eye"), new Target("HeadStart glass")};
    private final Target layer = new Target("HeadStart HUD");
    private final Target[] outline = {new Target("HeadStart outline"), new Target("HeadStart glass outline")};
    private final Target[] hud3d = {new Target("HeadStart 3D HUD"), new Target("HeadStart glass 3D HUD")};
    private final Object[] projections = new Object[6];
    private final long[] takeIn = new long[IN_COUNT];
    private final long[] work = new long[WORK_COUNT];

    /** A target of our own, whose textures are lent to one of the game's. */
    private final class Target {
        final String name;
        Object target;

        Target(String name) {
            this.name = name;
        }

        /** Of this size, and of the formats `like` has. */
        Object fit(Object like, int width, int height) throws ReflectiveOperationException {
            if (target == null) {
                target = newTarget.newInstance(name, width, height, colorFormat.get(like), depthFormat.get(like));
            } else if (targetWidth.getInt(target) != width || targetHeight.getInt(target) != height) {
                resizeTarget.invoke(target, width, height);
            }
            return target;
        }

        void free() throws ReflectiveOperationException {
            if (target != null) destroyTarget.invoke(target);
            target = null;
        }
    }

    Eyes(Members m, Paths paths) {
        String net = "net.minecraft.client.", states = net + "renderer.state.", api = "com.mojang.renderpearl.api.";
        String vulkan = "com.mojang.renderpearl.backend.vulkan.";
        Class<?> minecraft = m.type(net + "Minecraft"), gameRenderer = m.type(net + "renderer.GameRenderer");
        Class<?> level = m.type(net + "renderer.LevelRenderer"), cameraClass = m.type(net + "Camera");
        renderer = paths.resolve("minecraft.gameRenderer");
        levelRenderer = paths.resolve("minecraft.levelRenderer");
        scoping = paths.resolve("minecraft.player.isScoping()");
        fovSetting = paths.resolve("minecraft.options.fov().get()");
        update = m.method(gameRenderer, "update(net.minecraft.client.DeltaTracker)");
        render = m.method(gameRenderer, "render()");
        renderLevel = m.method(gameRenderer, "renderLevel()");
        postEffects = m.method(gameRenderer, "applyPostEffects()");
        blur = m.method(gameRenderer, "processBlurEffect()");
        spyglass = m.declaredNamed(m.type(net + "gui.Hud"), "extractSpyglassOverlay");
        extractor = m.field(minecraft, "levelExtractor");
        culledAt = m.field(m.type(net + "renderer.extract.LevelExtractor"), "prevCamRotX");
        String cameraState = states + "level.CameraRenderState", stack = "com.mojang.blaze3d.vertex.PoseStack";
        bobHurt = m.method(gameRenderer, "bobHurt(" + cameraState + "," + stack + ")");
        bobView = m.method(gameRenderer, "bobView(" + cameraState + "," + stack + ")");
        hand = m.method(gameRenderer, "renderItemInHand(" + cameraState + "," + states + "level.PlayerRenderState," + api + "textures.GpuTextureView)");
        blitOutline = m.method(level, "blitEntityOutline()");
        compile = m.method(level, "compileSections(" + cameraState + ")");
        gizmos = m.method(level, "finalizeGizmoCollection()");
        upload = m.method(m.type(net + "renderer.chunk.SectionRenderDispatcher"), "uploadTerrainBuffersToGpu()");
        hidden = m.method(m.type(net + "renderer.SectionOcclusionGraph"), "update(" + cameraState + ",int," + states + "level.ChunkLoadingRenderState)");

        prepareFrustum = m.declaredNamed(cameraClass, "prepareCullFrustum");
        cullFrustum = m.field(cameraClass, "cullFrustum");
        capturedFrustum = m.field(cameraClass, "capturedFrustum");
        cameraFar = m.field(cameraClass, "depthFar");
        cameraFov = m.method(cameraClass, "getFov()");
        cameraAt = m.method(cameraClass, "position()");
        viewRotation = m.method(cameraClass, "getViewRotationMatrix(org.joml.Matrix4f)");
        Class<?> frustum = m.type(net + "renderer.culling.Frustum");
        newFrustum = m.constructor(frustum, "org.joml.Matrix4fc,org.joml.Matrix4f");
        setFrustumAt = m.method(frustum, "prepare(double,double,double)");
        Class<?> matrix = m.type("org.joml.Matrix4f");
        newMatrix = m.constructor(matrix, "");
        matrixGet = m.method(matrix, "get(" + float[].class.getName() + ")");
        matrixSet = m.method(matrix, "set(" + float[].class.getName() + ")");
        matrixPerspective = m.method(matrix, "perspective(float,float,float,float,boolean)");
        newVec4 = m.constructor(m.type("org.joml.Vector4f"), "float,float,float,float");
        Class<?> vec3 = m.type("net.minecraft.world.phys.Vec3");
        vx = m.field(vec3, "x");
        vy = m.field(vec3, "y");
        vz = m.field(vec3, "z");

        mainTarget = m.field(gameRenderer, "mainRenderTarget");
        hudTarget = m.field(gameRenderer, "hud3DTarget");
        outlineTarget = m.field(level, "entityOutlineTarget");
        gameState = m.field(gameRenderer, "gameRenderState");
        client = m.field(gameRenderer, "minecraft");
        globals = m.field(gameRenderer, "globalSettingsUniform");
        hudProjection = m.field(gameRenderer, "hudProjection");
        projectionMatrix = m.method(typeOf(hudProjection), "getMatrix(org.joml.Matrix4f)");
        updateGlobals = m.method(typeOf(globals), "update(int,int,double,long,float,int,net.minecraft.world.phys.Vec3,boolean)");
        Class<?> state = m.type(states + "GameRenderState"), levels = m.type(states + "level.LevelRenderState");
        levelState = m.field(state, "levelRenderState");
        options = m.field(state, "optionsRenderState");
        window = m.field(state, "windowRenderState");
        limit = m.field(state, "framerateLimit");
        windowWidth = m.field(typeOf(window), "width");
        windowHeight = m.field(typeOf(window), "height");
        effectScale = m.field(typeOf(options), "screenEffectScale");
        glint = m.field(typeOf(options), "glintStrength");
        blurriness = m.field(typeOf(options), "menuBackgroundBlurriness");
        filtering = m.field(typeOf(options), "textureFiltering");
        rgss = m.constant(typeOf(filtering), "RGSS");
        camera = m.field(levels, "cameraRenderState");
        entities = m.field(levels, "entityRenderStates");
        blockEntities = m.field(levels, "blockEntityRenderStates");
        breaking = m.field(levels, "blockBreakingRenderStates");
        newSky = m.field(levels, "shouldResetSkyRenderer");
        newSampler = m.field(levels, "shouldResetChunkLayerSampler");
        compiledCallback = m.field(levels, "playerCompiledSectionCallback");
        gameTime = m.field(levels, "gameTime");
        worldPartial = m.field(levels, "worldPartialTicks");
        cameraPos = m.field(typeOf(camera), "pos");
        cameraProjection = m.field(typeOf(camera), "projectionMatrix");

        Class<?> target = m.type("com.mojang.blaze3d.pipeline.RenderTarget");
        targetWidth = m.field(target, "width");
        targetHeight = m.field(target, "height");
        colorFormat = m.field(target, "colorFormat");
        depthFormat = m.field(target, "depthFormat");
        colorTexture = m.field(target, "colorTexture");
        colorView = m.field(target, "colorTextureView");
        depthTexture = m.field(target, "depthTexture");
        depthView = m.field(target, "depthTextureView");
        contents = new Field[] {targetWidth, targetHeight, colorTexture, colorView, depthTexture, depthView};
        resizeTarget = m.method(target, "resize(int,int)");
        destroyTarget = m.method(target, "destroyBuffers()");
        // 26.3's has the depth to draw against as well.
        blend = m.declaredNamed(target, "blitAndBlendToTexture");
        newTarget = m.constructor(m.type("com.mojang.blaze3d.pipeline.TextureTarget"), "java.lang.String,int,int," + api + "GpuFormat," + api + "GpuFormat");
        rgba8 = m.constant(m.type(api + "GpuFormat"), "RGBA8_UNORM");

        Class<?> buffer = m.type(net + "renderer.ProjectionMatrixBuffer"), system = m.type("com.mojang.blaze3d.systems.RenderSystem");
        newProjectionBuffer = m.constructor(buffer, "java.lang.String");
        projectionBuffer = m.method(buffer, "getBuffer(org.joml.Matrix4f)");
        setProjection = m.method(system, "setProjectionMatrix(" + api + "buffers.GpuBufferSlice,com.mojang.blaze3d.ProjectionType)");
        perspective = m.constant(m.type("com.mojang.blaze3d.ProjectionType"), "PERSPECTIVE");
        device = m.method(system, "getDevice()");
        commandEncoder = m.method(m.type(api + "device.GpuDevice"), "createCommandEncoder()");
        Class<?> encoder = m.type(api + "commands.CommandEncoder");
        clearColor = m.method(encoder, "clearColorTexture(" + api + "textures.GpuTexture,org.joml.Vector4fc)");

        backend = m.field(m.type("com.mojang.renderpearl.frontend.FrontendGpuDevice"), "backend");
        encoderBackend = m.method(m.type("com.mojang.renderpearl.frontend.FrontendCommandEncoder"), "backend()");
        vulkanDevice = m.type(vulkan + "VulkanDevice");
        vulkanTexture = m.type(vulkan + "VulkanGpuTexture");
        Class<?> vulkanEncoder = m.type(vulkan + "VulkanCommandEncoder");
        submission = m.field(vulkanEncoder, "submissionBuilder");
        endCommands = m.method(vulkanEncoder, "endCommandBuffer()");
        newSubmission = m.method(m.type(vulkan + "VulkanQueue"), "beginSubmit()");
        sendSubmission = m.method(typeOf(submission), "close()");
        execute = m.method(vulkanEncoder, "execute(org.lwjgl.vulkan.VkCommandBuffer)");
        signal = m.method(vulkanEncoder, "signalSemaphore(long,long,long)");
        await = m.method(vulkanEncoder, "waitSemaphore(long,long,long)");
        vkDevice = m.method(vulkanDevice, "vkDevice()");
        queue = m.method(vulkanDevice, "graphicsQueue()");
        family = m.method(m.type(vulkan + "VulkanQueue"), "queueFamilyIndex()");
        image = m.method(vulkanTexture, "vkImage()");
        address = m.method(m.type("org.lwjgl.system.Pointer$Default"), "address()");
        card = m.method(m.type("org.lwjgl.vulkan.VkDevice"), "getPhysicalDevice()");
        instance = m.method(m.type("org.lwjgl.vulkan.VkPhysicalDevice"), "getInstance()");
        newCommands = m.constructor(m.type("org.lwjgl.vulkan.VkCommandBuffer"), "long,org.lwjgl.vulkan.VkDevice");

        renderFrame = m.method(minecraft, "renderFrame(boolean)");
        surface = m.field(minecraft, "windowSurface");
        reconfigure = m.field(minecraft, "windowSurfaceNeedsReconfiguring");
        Class<?> surfaces = m.type(api + "device.GpuSurface"), settings = m.type(api + "device.GpuSurface$Configuration");
        Class<?> modes = m.type(api + "device.GpuSurface$PresentMode");
        surfaceTrouble = m.type(api + "device.SurfaceException");
        configure = m.method(surfaces, "configure(" + api + "device.GpuSurface$Configuration)");
        presentModes = m.method(surfaces, "supportedPresentModes()");
        configuration = m.method(surfaces, "currentConfiguration()");
        vsyncMode = m.method(modes, "getSupportedVsyncMode(java.util.Collection,boolean)");
        configurationWidth = m.method(settings, "width()");
        configurationHeight = m.method(settings, "height()");
        newConfiguration = m.constructor(settings, "int,int," + api + "device.GpuSurface$PresentMode");

        gui = m.field(minecraft, "gui");
        hud = m.field(typeOf(gui), "hud");
        gameMode = m.field(minecraft, "gameMode");
        hitResult = m.field(minecraft, "hitResult");
        playerMode = m.method(typeOf(gameMode), "getPlayerMode()");
        spectator = m.constant(m.type("net.minecraft.world.level.GameType"), "SPECTATOR");
        spectatorCrosshair = m.method(typeOf(hud), "canRenderCrosshairForSpectator(net.minecraft.world.phys.HitResult)");
    }

    private static Class<?> typeOf(Field field) {
        return field == null ? null : field.getType();
    }

    List<Patch> patches() {
        List<Patch> out = new ArrayList<>();
        out.add(new Patch(Patch.Kind.AFTER_CALL, SURFACE, renderFrame, configure, 0, -1));
        out.add(start(UPDATE, update));
        out.add(end(FRUSTUM, prepareFrustum));
        out.add(start(RENDER, render));
        out.add(end(RENDERED, render));
        out.add(start(LEVEL, renderLevel));
        out.add(start(OUTLINE, blitOutline));
        out.add(start(POST, postEffects));
        out.add(start(BLUR, blur));
        out.add(start(BOB_HURT, bobHurt));
        out.add(start(BOB_VIEW, bobView));
        out.add(start(HAND, hand));
        out.add(end(HAND_DRAWN, hand));
        out.add(start(COMPILE, compile));
        out.add(start(GIZMOS, gizmos));
        out.add(start(UPLOAD, upload));
        out.add(start(HIDDEN, hidden));
        out.add(start(SPYGLASS, spyglass));
        return out;
    }

    private static Patch start(int site, Method target) {
        return new Patch(Patch.Kind.SKIP_AT_START, site, target, null, 0, -1);
    }

    private static Patch end(int site, Method target) {
        return new Patch(Patch.Kind.BEFORE_RETURN, site, target, null, 0, -1);
    }

    /** The player is inside this frame, as the frame's camera was placed. */
    boolean stands() {
        return stands;
    }

    /** This frame is to be drawn for each eye in 3D. */
    boolean deep() {
        return mode == DEEP;
    }

    boolean call(int site, Object a) {
        if (failed) {
            if (site == UPDATE) letGo(a);
            return false;
        }
        if (trouble != null) return false;
        try {
            return at(site, a);
        } catch (GameThrew t) {
            fail("the game threw", t.getCause());
            throw t;
        } catch (Throwable t) {
            // Out of a hook it would end the game, which goes on in one picture.
            Throwable cause = t instanceof InvocationTargetException && t.getCause() != null ? t.getCause() : t;
            if (eye >= 0) trouble = cause;
            else fail("hook site " + site + " threw", cause);
            return false;
        }
    }

    /** The host has taken its hooks out, so nothing here is called again but what drawAll is in the middle of. */
    void stop(Throwable why) {
        stopped = true;
        if (eye >= 0) trouble = why;
        else if (!failed) fail("the hooks are out", why);
        else letGo(rendererNow);
    }

    /** What the game was lent is put back. */
    private void fail(String what, Throwable cause) {
        failed = true;
        mode = OFF;
        StringWriter trace = new StringWriter();
        cause.printStackTrace(new PrintWriter(trace));
        Host.log("3d: " + what + ": " + trace);
        try {
            giveBack();
        } catch (ReflectiveOperationException e) {
            Host.log("3d: the game's own pictures could not be put back: " + e);
        }
        Host.eyesRefuse("drawing a frame for each eye failed: " + cause);
        if (stopped) letGo(rendererNow);
    }

    /** The native side lets go of the headset, the 3D screen and the mouse pointer at a frame's start. */
    private void letGo(Object gameRenderer) {
        if (letGo) return;
        letGo = true;
        Host.eyesBegin();
        try {
            free();
            if (unsynced) reconfigure.setBoolean(client.get(gameRenderer), true);
        } catch (ReflectiveOperationException e) {
            Host.log("3d: not all could be let go of: " + e);
        }
        unsynced = false;
    }

    private void free() throws ReflectiveOperationException {
        for (Target[] of : List.of(eyes, outline, hud3d, new Target[] {layer})) for (Target t : of) t.free();
    }

    /** What a method of the game's own threw as it drew for us, which is the game's to know. */
    static final class GameThrew extends RuntimeException {
        private static final long serialVersionUID = 1;

        GameThrew(Throwable cause) {
            super(cause);
        }
    }

    /** The game's own `method` draws. */
    private void draw(Method method, Object on) throws ReflectiveOperationException {
        try {
            method.invoke(on);
        } catch (InvocationTargetException e) {
            // What went wrong with us before it may be why.
            if (trouble != null) e.getCause().addSuppressed(trouble);
            throw new GameThrew(e.getCause());
        }
    }

    private boolean at(int site, Object a) throws ReflectiveOperationException {
        switch (site) {
            case UPDATE -> begin(a);
            case FRUSTUM -> widenFrustum(a);
            case RENDER -> renders(a);
            case LEVEL -> {
                if (eye >= 0 || !rendering || !(stands || mode == DEEP)) return false;
                drawAll(a);
                return true;
            }
            case OUTLINE -> {
                return eye < 0 && drew;
            }
            case POST -> {
                if (eye >= 0 || !drew) return false;
                lend(mainTarget.get(rendererNow), layer.target);
                Object encoder = commandEncoder.invoke(device.invoke(null));
                clearColor.invoke(encoder, colorTexture.get(layer.target), newVec4.newInstance(0f, 0f, 0f, 0f));
                return true;
            }
            case RENDERED -> {
                rendering = false;
                handOver();
            }
            // It is in the glass before the player's eye.
            case SPYGLASS -> {
                return stands;
            }
            case BLUR -> {
                return blurBehindMenu();
            }
            case BOB_HURT, BOB_VIEW -> {
                return stands && eye >= 0;
            }
            case HAND -> {
                if (eye == GLASS) return true;
                handProjection(false);
            }
            case HAND_DRAWN -> handProjection(true);
            // Every eye is drawn from what the frame before left, and the last steps it on.
            case COMPILE, UPLOAD, HIDDEN -> {
                return eye >= 0 && eye < count - 1;
            }
            // The first eye has emptied what the frame collected, and keeps it for the others.
            case GIZMOS -> {
                return eye >= 1;
            }
            case SURFACE -> configured(a);
            default -> throw new IllegalArgumentException("no hook site " + site);
        }
        return false;
    }

    private void begin(Object gameRenderer) throws ReflectiveOperationException {
        // A frame the game left half way, by a crash report it recovered from.
        if (mainContents != null) giveBack();
        rendererNow = gameRenderer;
        stands = false;
        drew = false;
        int was = mode;
        mode = Host.eyesBegin();
        boolean up = mode == HEADSET || mode == HEADSET_FLAT;
        if (up != unsynced) {
            unsynced = up;
            reconfigure.setBoolean(client.get(gameRenderer), true);
        }
        if (mode == OFF && was != OFF) free();
    }

    /**
     * Whether the player stands inside this frame, whose clean camera is `in`, as Host.frame has it. The head is in
     * `standing` then, laid out as Host.frame's answer.
     */
    boolean stand(double[] in, double[] gates) {
        stands = mode == HEADSET && !failed && Host.eyesStand(in, gates, truth(scoping), number(fovSetting), standing);
        return stands;
    }

    /**
     * Where the clean eye is, in the view of the head whose rotation is `head`. That is where the hand is, and the glass is
     * looked through from there, turned as the clean view is in the head's: `aim`. Both are x, y, z, w.
     */
    void handFrom(double[] in, double[] head, double[] aim) {
        double[] v = Minecraft.rotate(-head[0], -head[1], -head[2], head[3], in[2] - standing[3], in[3] - standing[4], in[4] - standing[5]);
        handX = v[0];
        handY = v[1];
        handZ = v[2];
        System.arraycopy(glassEye(v, aim, standing[GLASS_LENS]), 0, standing, GLASS_EYE, EYE_COUNT);
    }

    static double[] glassEye(double[] at, double[] aim, double lens) {
        return new double[] {at[0], at[1], at[2], aim[0], aim[1], aim[2], aim[3], -lens, lens, lens, -lens};
    }

    private boolean glass() {
        return standing[GLASS_SIZE] > 0;
    }

    float handX() {
        return (float) handX;
    }

    float handY() {
        return (float) handY;
    }

    float handZ() {
        return (float) handZ;
    }

    /** The game hides what this cannot see, so it has to hold what either eye does. */
    private void widenFrustum(Object cam) throws ReflectiveOperationException {
        if (!(stands || mode == DEEP) || capturedFrustum.get(cam) != null) {
            culledBy = null;
            return;
        }
        double across, tall, aside;
        if (stands) {
            double[] reach = EyeMath.reach(standing, EYES, glass() ? 3 : 2);
            across = reach[0];
            tall = reach[1];
            aside = 0;
            for (int e = 0; e < (glass() ? 3 : 2); e++) {
                int o = EYES + e * EYE_COUNT;
                aside = Math.max(aside, Math.sqrt(standing[o] * standing[o] + standing[o + 1] * standing[o + 1] + standing[o + 2] * standing[o + 2]));
            }
        } else {
            tall = Math.tan(Math.toRadians(Math.max(((Number) cameraFov.invoke(cam)).doubleValue(), number(fovSetting))) / 2);
            Object size = window.get(gameState.get(Paths.object(renderer)));
            int width = windowWidth.getInt(size), height = windowHeight.getInt(size);
            if (width <= 0 || height <= 0) return;
            across = tall * width / height;
            aside = Host.eyesApart(1 / across);
        }
        Object rotation = viewRotation.invoke(cam, newMatrix.newInstance());
        Object projection = matrixPerspective.invoke(newMatrix.newInstance(), (float) (2 * Math.atan(tall * WIDER)), (float) (across / tall), (float) NEAR,
                cameraFar.getFloat(cam), false);
        Object frustum = newFrustum.newInstance(rotation, projection);
        // From far enough back that both eyes are in it. The rotation's third row is the way back.
        float[] r = new float[16];
        matrixGet.invoke(rotation, (Object) r);
        // The game goes by a new one after two degrees up or to the side, and knows nothing of a roll or of our reach.
        culledAcross = Math.min(culledAcross, across);
        culledTall = Math.min(culledTall, tall);
        if (culledBy == null || across > culledAcross * WIDER || tall > culledTall * WIDER || EyeMath.along(r, culledBy) < TURNED) {
            culledAt.setDouble(extractor.get(client.get(Paths.object(renderer))), Double.NaN);
            culledBy = r;
            culledAcross = across;
            culledTall = tall;
        }
        double back = aside / Math.min(across, tall);
        Object at = cameraAt.invoke(cam);
        setFrustumAt.invoke(frustum, vx.getDouble(at) + r[2] * back, vy.getDouble(at) + r[6] * back, vz.getDouble(at) + r[10] * back);
        cullFrustum.set(cam, frustum);
    }

    private void renders(Object gameRenderer) throws ReflectiveOperationException {
        rendering = true;
        if (mode != HEADSET && mode != HEADSET_FLAT) return;
        Object state = gameState.get(gameRenderer);
        // The headset paces the game (Host.eyesBegin).
        limit.setInt(state, UNLIMITED);
        // Nausea and portals bend the whole view.
        if (stands) effectScale.setFloat(options.get(state), 0);
    }

    private void drawAll(Object gameRenderer) throws ReflectiveOperationException {
        Object state = gameState.get(gameRenderer), size = window.get(state), world = levelState.get(state);
        Object level = Paths.object(levelRenderer), main = mainTarget.get(gameRenderer);
        int width = windowWidth.getInt(size), height = windowHeight.getInt(size);
        boolean whole = false;
        layer.fit(main, width, height);
        Object outlines = outlineTarget.get(level), hud = hudTarget.get(gameRenderer);
        mainContents = contentsOf(main);
        Object[] outlineContents = contentsOf(outlines), hudContents = contentsOf(hud);

        Object cam = camera.get(world), projection = cameraProjection.get(cam);
        float[] game = new float[16];
        matrixGet.invoke(projection, (Object) game);
        List<?>[] drawn = {copyOf(entities.get(world)), copyOf(blockEntities.get(world)), copyOf(breaking.get(world))};
        Object callback = compiledCallback.get(world);
        count = stands && glass() ? 3 : 2;
        try {
            for (eye = 0; eye < count; eye++) {
                int eyeWidth = !stands ? width : (int) standing[eye == GLASS ? GLASS_SIZE : WIDTH];
                int eyeHeight = !stands ? height : (int) standing[eye == GLASS ? GLASS_SIZE : HEIGHT];
                if (stands && eye != 1) {
                    int which = eye == GLASS ? 1 : 0;
                    lend(outlines, outline[which].fit(outlines, eyeWidth, eyeHeight));
                    lend(hud, hud3d[which].fit(hud, eyeWidth, eyeHeight));
                    windowWidth.setInt(size, eyeWidth);
                    windowHeight.setInt(size, eyeHeight);
                    tellSize(gameRenderer, state, eyeWidth, eyeHeight);
                }
                lend(main, eyes[eye].fit(main, eyeWidth, eyeHeight));
                matrixSet.invoke(projection, (Object) eyeProjection(game, eye));
                compiledCallback.set(world, eye == count - 1 ? callback : null);
                if (eye > 0) {
                    refill(entities.get(world), drawn[0]);
                    refill(blockEntities.get(world), drawn[1]);
                    refill(breaking.get(world), drawn[2]);
                    newSky.setBoolean(world, false);
                    newSampler.setBoolean(world, false);
                }
                draw(renderLevel, gameRenderer);
                draw(blitOutline, level);
                draw(postEffects, gameRenderer);
                if (trouble != null) throw new IllegalStateException(trouble);
            }
            whole = true;
        } finally {
            eye = -1;
            trouble = null;
            if (!whole) {
                refill(entities.get(world), drawn[0]);
                refill(blockEntities.get(world), drawn[1]);
                refill(breaking.get(world), drawn[2]);
            }
            matrixSet.invoke(projection, (Object) game);
            compiledCallback.set(world, callback);
            put(outlines, outlineContents);
            put(hud, hudContents);
            if (stands) {
                windowWidth.setInt(size, width);
                windowHeight.setInt(size, height);
                tellSize(gameRenderer, state, width, height);
            }
        }
        // The game takes its picture of the world for the list of worlds now.
        lend(main, eyes[0].target);
        drew = true;
    }

    private static List<?> copyOf(Object list) {
        return new ArrayList<>((List<?>) list);
    }

    @SuppressWarnings("unchecked")
    private static void refill(Object list, List<?> with) {
        List<Object> to = (List<Object>) list;
        to.clear();
        to.addAll(with);
    }

    private float[] eyeProjection(float[] game, int e) {
        if (stands) return EyeMath.product(lensOf(game, e), EyeMath.toEye(standing, EYES + e * EYE_COUNT));
        return e == 0 ? game : EyeMath.product(game, EyeMath.moved(-Host.eyesApart(game[0]), 0, 0));
    }

    private float[] lensOf(float[] game, int e) {
        int o = EYES + e * EYE_COUNT + 7;
        return EyeMath.lens(game, standing[o], standing[o + 1], standing[o + 2], standing[o + 3]);
    }

    /** The hand is drawn through a projection of its own, and what lies over the whole view (fire, water) after it. */
    private void handProjection(boolean over) throws ReflectiveOperationException {
        if (eye < 0 || (!stands && eye == 0)) return;
        Object matrix = newMatrix.newInstance();
        projectionMatrix.invoke(hudProjection.get(rendererNow), matrix);
        float[] game = new float[16];
        matrixGet.invoke(matrix, (Object) game);
        float[] seen;
        if (stands) {
            int o = EYES + eye * EYE_COUNT;
            seen = EyeMath.product(lensOf(game, eye), over ? EyeMath.turnedBack(standing, o) : EyeMath.toEye(standing, o));
        } else {
            // By its own scale across, so that the hand is as far off as the world shows it.
            seen = over ? game : EyeMath.product(game, EyeMath.moved(-Host.eyesApart(game[0]), 0, 0));
        }
        matrixSet.invoke(matrix, (Object) seen);
        int which = eye * 2 + (over ? 1 : 0);
        if (projections[which] == null) projections[which] = newProjectionBuffer.newInstance("HeadStart hand " + which);
        setProjection.invoke(null, projectionBuffer.invoke(projections[which], matrix), perspective);
    }

    /** A menu over the world blurs what is behind it, which is in the eyes and not in the HUD's own picture. */
    private boolean blurBehindMenu() throws ReflectiveOperationException {
        if (!drew || eye >= 0) return false;
        Object main = mainTarget.get(rendererNow);
        try {
            for (eye = 0; eye < 2; eye++) {
                lend(main, eyes[eye].target);
                draw(blur, rendererNow);
            }
        } finally {
            eye = -1;
            lend(main, layer.target);
        }
        return true;
    }

    private void tellSize(Object gameRenderer, Object state, int width, int height) throws ReflectiveOperationException {
        Object chosen = options.get(state), world = levelState.get(state);
        updateGlobals.invoke(globals.get(gameRenderer), width, height, glint.getDouble(chosen), gameTime.getLong(world), worldPartial.getFloat(world),
                blurriness.getInt(chosen), cameraPos.get(camera.get(world)), filtering.get(chosen) == rgss);
    }

    private Object[] contentsOf(Object target) throws IllegalAccessException {
        Object[] out = new Object[contents.length];
        for (int i = 0; i < out.length; i++) out[i] = contents[i].get(target);
        return out;
    }

    private void put(Object target, Object[] what) throws IllegalAccessException {
        for (int i = 0; i < what.length; i++) contents[i].set(target, what[i]);
    }

    /** The game's `target` draws into the textures of `from` until it has its own again. */
    private void lend(Object target, Object from) throws IllegalAccessException {
        for (Field f : contents) f.set(target, f.get(from));
    }

    private void giveBack() throws IllegalAccessException {
        eye = -1;
        if (mainContents == null) return;
        put(mainTarget.get(rendererNow), mainContents);
        mainContents = null;
    }

    private static boolean truth(Paths.Path path) {
        return Boolean.TRUE.equals(Paths.object(path));
    }

    private static double number(Paths.Path path) {
        return Paths.object(path) instanceof Number n ? n.doubleValue() : 0;
    }

    private void handOver() throws ReflectiveOperationException {
        giveBack();
        if (mode == OFF) return;
        Object front = device.invoke(null), behind = backend.get(front);
        if (!vulkanDevice.isInstance(behind)) {
            failed = true;
            mode = OFF;
            Host.eyesRefuse("the game draws with OpenGL, and 3D needs Vulkan");
            return;
        }
        Object main = mainTarget.get(rendererNow), vk = vkDevice.invoke(behind);
        Object physical = card.invoke(vk);
        takeIn[IN_INSTANCE] = (Long) address.invoke(instance.invoke(physical));
        takeIn[IN_CARD] = (Long) address.invoke(physical);
        takeIn[IN_DEVICE] = (Long) address.invoke(vk);
        takeIn[IN_FAMILY] = ((Number) family.invoke(queue.invoke(behind))).longValue();
        for (int i = 0; i < 2; i++) takeIn[IN_EYES + i] = drew ? imageOf(eyes[i].target) : 0;
        takeIn[IN_EYES + 2] = drew ? targetWidth.getInt(eyes[0].target) : 0;
        takeIn[IN_EYES + 3] = drew ? targetHeight.getInt(eyes[0].target) : 0;
        if (drew && count > GLASS) picture(IN_GLASS, eyes[GLASS].target);
        else takeIn[IN_GLASS] = 0;
        picture(IN_SCREEN, drew ? layer.target : main);
        picture(IN_WINDOW, main);

        Object encoder = commandEncoder.invoke(front), under = encoderBackend.invoke(encoder);
        if (!Host.eyesTake(takeIn, work)) return;
        run(under, vk);
        // The window has the left eye, and the HUD over it as it would be over the world.
        if (stands && drew) {
            if (blend.getParameterCount() == 2) blend.invoke(layer.target, colorView.get(main), depthView.get(main));
            else blend.invoke(layer.target, colorView.get(main));
        }
        send(under, queue.invoke(behind));
        if (Host.eyesTaken(work)) run(under, vk);
    }

    private long imageOf(Object target) throws ReflectiveOperationException {
        if (colorFormat.get(target) != rgba8) throw new IllegalStateException("the game's picture is in the format " + colorFormat.get(target));
        Object texture = colorTexture.get(target);
        if (!vulkanTexture.isInstance(texture)) throw new IllegalStateException("the game's picture is a " + texture.getClass().getName());
        return (Long) image.invoke(texture);
    }

    private void picture(int at, Object target) throws ReflectiveOperationException {
        takeIn[at] = imageOf(target);
        takeIn[at + 1] = targetWidth.getInt(target);
        takeIn[at + 2] = targetHeight.getInt(target);
    }

    /**
     * Gives the graphics card what the game has asked for so far. The game's own submit would count it as a frame,
     * and wait at the end of this one for the card to have drawn the world of this same frame.
     */
    private void send(Object encoder, Object to) throws ReflectiveOperationException {
        endCommands.invoke(encoder);
        Object next = newSubmission.invoke(to), full = submission.get(encoder);
        submission.set(encoder, next);
        sendSubmission.invoke(full);
    }

    /** Whether the game has a crosshair for this player: a spectator has one only on what they can open or become. */
    boolean hasCrosshair() throws ReflectiveOperationException {
        Object minecraft = client.get(rendererNow);
        return playerMode.invoke(gameMode.get(minecraft)) != spectator
                || (Boolean) spectatorCrosshair.invoke(hud.get(gui.get(minecraft)), hitResult.get(minecraft));
    }

    private void run(Object encoder, Object vk) throws ReflectiveOperationException {
        if (work[WORK_WAITS] != 0) await.invoke(encoder, work[WORK_WAITS], work[WORK_WAITS_FOR], EVERY_STAGE);
        execute.invoke(encoder, newCommands.newInstance(work[WORK_COMMANDS], vk));
        if (work[WORK_SIGNALS] != 0) signal.invoke(encoder, work[WORK_SIGNALS], work[WORK_SIGNALS_WITH], EVERY_STAGE);
    }

    /** The game has set its window up again, with the player's vsync: a headset has a pace of its own. */
    private void configured(Object minecraft) throws ReflectiveOperationException {
        if (!unsynced) return;
        Object its = surface.get(minecraft);
        Optional<?> now = (Optional<?>) configuration.invoke(its);
        if (now.isEmpty()) return;
        Object how = vsyncMode.invoke(null, (Collection<?>) presentModes.invoke(its), false);
        try {
            configure.invoke(its, newConfiguration.newInstance(configurationWidth.invoke(now.get()), configurationHeight.invoke(now.get()), how));
        } catch (InvocationTargetException e) {
            if (!surfaceTrouble.isInstance(e.getCause())) throw e;
            // The window changed in between, which the game answers the same way: it sets it up again next frame.
            reconfigure.setBoolean(minecraft, true);
        }
    }
}
