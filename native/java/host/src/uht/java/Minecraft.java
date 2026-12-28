// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

package uht.java;

import java.lang.reflect.Constructor;
import java.lang.reflect.Field;
import java.lang.reflect.Method;
import java.lang.reflect.Modifier;
import java.util.List;
import java.util.Map;

import com.cameraunlock.core.bytecode.Patch;

/**
 * Minecraft: Java Edition, after minecraft-java-edition-headtracking
 * (versions/mc26_2 CameraMixin and HudCrosshairMixin, versions/shared). Every
 * game name comes from the profile's [[module]] table; JOML's are a library's
 * public API and are named here.
 *
 * The pose goes onto the camera right after Camera.update has aligned it with
 * the player and before update builds the cull frustum from it, so the world is
 * culled against the view the frame shows. Picking, attacks and projectiles
 * read the player's own rotation, which the mouse keeps, so aim stays clean.
 * The first-person hand is drawn in view space through a projection of its own
 * (the camera's hudFov), so it would turn with the head; it is turned back by
 * the head's rotation and then on by the shortest arc that puts the clean aim,
 * seen through the hand's projection, where the world's projection shows it.
 */
final class Minecraft implements Host.Module {
    private static final int CAMERA = 1;
    private static final int CROSSHAIR = 2;
    private static final int CROSSHAIR_END = 3;
    private static final int LIVING_STATE = 4;
    private static final int HAND = 5;
    private static final int HAND_END = 6;

    // Host.frame's slots, as the native side (host.cpp FrameIn, FrameOut) lays them out.
    private static final int IN_YAW = 0, IN_PITCH = 1, IN_X = 2, IN_Y = 3, IN_Z = 4, IN_FOV = 5, IN_COUNT = 6;
    private static final int OUT_YAW = 0, OUT_PITCH = 1, OUT_ROLL_Z = 2, OUT_X = 3, OUT_Y = 4, OUT_Z = 5;
    private static final int OUT_HEAD_YAW = 6, OUT_HEAD_PITCH = 7, OUT_HEAD_APPLIES = 9, OUT_COUNT = 10;

    // Jitter on the hit distance would shake the crosshair (fleet
    // CrosshairCompensation: smoothing 0.5).
    private static final double CROSSHAIR_SMOOTHING_SECONDS = 0.05;
    private static final double FIRST_FRAME_SECONDS = 1.0 / 60;
    private static final double LONGEST_FRAME_SECONDS = 0.25;

    private final Method update, aligned, setRotation, setPosition, yaw, pitch, position, fov, detached;
    private final Field rotation;
    private final Field[] basis;
    private final Object[] basisRest;
    private final Field vx, vy, vz;
    private final Constructor<?> vec3;
    private final Paths.Path player, level, hitResult, gameRenderer, window, deltaTracker;
    private final Method partialTick, guiWidth, guiHeight, project, eye, viewVector, hitLocation, hitType;
    private final Object miss;
    private final Method clip;
    private final Constructor<?> clipContext;
    private final Object clipBlock, clipFluid;
    private final Method hudCrosshair, graphicsPose, matrixPush, matrixTranslate, matrixPop;
    private final Method rotateZ, rotateVector;
    private final Field vector3fX, vector3fY, vector3fZ;
    private final Method livingExtract;
    private final Method handSubmit, posePush, poseMul, poseMove, posePop;
    private final int graphicsSlot, livingSlot, livingStateSlot, handPoseSlot;
    private final Constructor<?> newQuaternion;
    private final Method quaternionConjugate, quaternionMul, quaternionSet, quaternionSetComponents;
    private final Field quaternionX, quaternionY, quaternionZ, quaternionW;
    private final Field hudFov;
    private final Field stateYaw, statePitch;

    private final double reticleDistance;
    private final boolean head;
    private final double headMultiplier, headYawLimit, headUpLimit, headDownLimit;

    private final double[] frameIn = new double[IN_COUNT];
    private final double[] frameOut = new double[OUT_COUNT];

    // Written on the render thread and read there only.
    private boolean applied;
    private double headYaw, headPitch;
    // The player whose head turns in this frame's render states, or null when none does;
    // livingState runs for every living entity drawn, so the player path is walked here once.
    private Object turningPlayer;
    // The camera the frame was drawn with, which the crosshair projects through.
    private Object lastCamera;
    // The camera's rotation before the pose, and from the tracked view back to it.
    private Object cleanRotation, viewToAim, handRotation;
    private boolean handPushed;
    private boolean crosshairPushed;
    private boolean crosshairShown;
    // The camera is not at the player's eyes, where the game draws no crosshair.
    private boolean lastDetached;
    private double smoothedDistance;
    private long lastCrosshairNanos;
    // Null until the player has 3D or VR on. Set by the thread that patches the classes for it.
    private volatile Eyes eyes;

    Minecraft(Members m, Paths paths, Map<String, String> keys) {
        ModuleKeys k = new ModuleKeys("java.minecraft", keys, m);
        Class<?> camera = m.type(k.get("camera"));
        Code code = new Code(m);
        aligned = m.declaredNamed(camera, k.get("camera_aligned"));
        update = code.caller(camera, aligned);
        setRotation = m.method(camera, k.get("camera_set_rotation"));
        setPosition = m.method(camera, k.get("camera_set_position"));
        yaw = m.method(camera, k.get("camera_yaw"));
        pitch = m.method(camera, k.get("camera_pitch"));
        position = m.method(camera, k.get("camera_position"));
        fov = m.method(camera, k.get("camera_fov"));
        hudFov = m.field(camera, k.get("camera_hud_fov"));
        detached = m.method(camera, k.get("camera_detached"));
        rotation = m.field(camera, k.get("camera_rotation"));
        String[] basisNames = k.list("camera_basis");
        String[] restNames = k.list("camera_basis_rest");
        if (basisNames.length != restNames.length) {
            m.missing.add("camera_basis and camera_basis_rest name " + basisNames.length + " and " + restNames.length
                    + " vectors; they pair up");
        }
        basis = new Field[basisNames.length];
        basisRest = new Object[basisNames.length];
        for (int i = 0; i < basisNames.length && i < restNames.length; i++) {
            basis[i] = m.field(camera, basisNames[i]);
            basisRest[i] = m.constant(camera, restNames[i]);
        }

        Class<?> vec = m.type(k.get("vec3"));
        vx = m.field(vec, k.get("vec3_x"));
        vy = m.field(vec, k.get("vec3_y"));
        vz = m.field(vec, k.get("vec3_z"));
        vec3 = m.constructor(vec, "double,double,double");

        player = paths.resolve(k.get("player"));
        level = paths.resolve(k.get("level"));
        hitResult = paths.resolve(k.get("hit_result"));
        gameRenderer = paths.resolve(k.get("game_renderer"));
        window = paths.resolve(k.get("window"));
        deltaTracker = paths.resolve(k.get("delta_tracker"));
        partialTick = m.method(typeOf(deltaTracker), k.get("partial_tick"));
        guiWidth = m.method(typeOf(window), k.get("gui_width"));
        guiHeight = m.method(typeOf(window), k.get("gui_height"));
        project = m.method(typeOf(gameRenderer), k.get("project"));
        eye = m.method(typeOf(player), k.get("eye"));
        viewVector = m.method(typeOf(player), k.get("view_vector"));
        hitLocation = m.method(typeOf(hitResult), k.get("hit_location"));
        hitType = m.method(typeOf(hitResult), k.get("hit_type"));
        miss = m.constant(hitType == null ? null : hitType.getReturnType(), k.get("hit_miss"));

        clip = m.method(typeOf(level), k.get("clip"));
        Class<?> context = m.type(k.get("clip_context"));
        clipContext = m.constructor(context, k.get("clip_context_args"));
        clipBlock = m.constant(clipContext == null ? null : clipContext.getParameterTypes()[2], k.get("clip_block"));
        clipFluid = m.constant(clipContext == null ? null : clipContext.getParameterTypes()[3], k.get("clip_fluid"));

        hudCrosshair = code.drawing(typeOf(paths.resolve(k.get("gui"))), k.get("crosshair_sprite"), k.get("crosshair_word"));
        Class<?> graphics = m.type(k.get("graphics"));
        graphicsSlot = slotOf(m, hudCrosshair, graphics);
        Class<?> stack = m.type("org.joml.Matrix3x2fStack");
        graphicsPose = m.bySignature(graphics, stack);
        matrixPush = m.method(stack, "pushMatrix()");
        matrixTranslate = m.method(stack, "translate(float,float)");
        matrixPop = m.method(stack, "popMatrix()");

        Class<?> quaternion = rotation == null ? null : rotation.getType();
        rotateZ = m.method(quaternion, "rotateZ(float)");
        Class<?> vectorc = basisRest.length > 0 && basisRest[0] != null ? m.type("org.joml.Vector3fc") : null;
        rotateVector = vectorc == null ? null : m.method(vectorc, "rotate(org.joml.Quaternionfc,org.joml.Vector3f)");
        Class<?> vector3f = basis.length > 0 && basis[0] != null ? basis[0].getType() : null;
        vector3fX = m.field(vector3f, "x");
        vector3fY = m.field(vector3f, "y");
        vector3fZ = m.field(vector3f, "z");

        Class<?> poseStack = m.type(k.get("pose_stack"));
        handSubmit = code.calledOnField(typeOf(gameRenderer), poseStack, k.get("hand_word"));
        handPoseSlot = slotOf(m, handSubmit, poseStack);
        posePush = m.method(poseStack, k.get("pose_stack_push"));
        // mulPose(Quaternionfc) in 26.2, rotate(Quaternionfc) in 26.3.
        poseMul = m.bySignature(poseStack, void.class, m.type("org.joml.Quaternionfc"));
        poseMove = m.method(poseStack, "translate(float,float,float)");
        posePop = m.method(poseStack, k.get("pose_stack_pop"));
        newQuaternion = m.constructor(quaternion, "org.joml.Quaternionfc");
        quaternionConjugate = m.method(quaternion, "conjugate()");
        quaternionSet = m.method(quaternion, "set(org.joml.Quaternionfc)");
        quaternionMul = m.method(quaternion, "mul(org.joml.Quaternionfc)");
        quaternionSetComponents = m.method(quaternion, "set(float,float,float,float)");
        quaternionX = m.field(quaternion, "x");
        quaternionY = m.field(quaternion, "y");
        quaternionZ = m.field(quaternion, "z");
        quaternionW = m.field(quaternion, "w");

        Class<?> living = m.type(k.get("living_renderer"));
        livingExtract = m.declaredNamed(living, k.get("living_extract"));
        livingSlot = slotOf(m, livingExtract, m.type(k.get("living_entity")));
        Class<?> state = m.type(k.get("living_state"));
        livingStateSlot = slotOf(m, livingExtract, state);
        stateYaw = m.field(state, k.get("living_state_yaw"));
        statePitch = m.field(state, k.get("living_state_pitch"));

        reticleDistance = k.number("reticle_distance_m");
        smoothedDistance = reticleDistance;
        head = k.get("head_enabled").equals("true");
        headMultiplier = k.number("head_multiplier");
        headYawLimit = k.number("head_yaw_limit_deg");
        headUpLimit = k.number("head_up_limit_deg");
        headDownLimit = k.number("head_down_limit_deg");
        k.finish();
    }

    void see(Eyes drawn) {
        eyes = drawn;
    }

    List<Patch> patches() {
        return List.of(
                new Patch(Patch.Kind.AFTER_CALL, CAMERA, update, aligned, 0, -1),
                new Patch(Patch.Kind.SKIP_AT_START, CROSSHAIR, hudCrosshair, null, graphicsSlot, -1),
                new Patch(Patch.Kind.BEFORE_RETURN, CROSSHAIR_END, hudCrosshair, null, graphicsSlot, -1),
                new Patch(Patch.Kind.BEFORE_RETURN, LIVING_STATE, livingExtract, null, livingSlot, livingStateSlot),
                new Patch(Patch.Kind.SKIP_AT_START, HAND, handSubmit, null, handPoseSlot, -1),
                new Patch(Patch.Kind.BEFORE_RETURN, HAND_END, handSubmit, null, handPoseSlot, -1));
    }

    /** The type the path reaches, or null when it did not resolve. */
    private static Class<?> typeOf(Paths.Path path) {
        return path == null ? null : path.type();
    }

    /** The local slot of the one `type` parameter of instance method `method`, or -1 once written down as missing. */
    static int slotOf(Members m, Method method, Class<?> type) {
        if (method == null || type == null) return -1;
        if (Modifier.isStatic(method.getModifiers())) {
            m.missing.add(method + " is static, and the hook reads its arguments as an instance method's");
            return -1;
        }
        int slot = 1;
        int found = -1;
        for (Class<?> p : method.getParameterTypes()) {
            if (p == type) {
                if (found >= 0) {
                    m.missing.add(method + " takes more than one " + type.getName());
                    return -1;
                }
                found = slot;
            }
            slot += p == long.class || p == double.class ? 2 : 1;
        }
        if (found < 0) m.missing.add(method + " takes no " + type.getName());
        return found;
    }

    @Override
    public boolean call(int site, Object a, Object b) {
        Eyes drawn = eyes;
        try {
            if (site == Eyes.RENDER && drawn != null && drawn.stands()) aimMark();
            if (site >= Eyes.FIRST_SITE) return drawn != null && drawn.call(site, a);
            switch (site) {
                case CAMERA -> camera(a);
                case CROSSHAIR -> {
                    return crosshairBegin(a);
                }
                case CROSSHAIR_END -> crosshairEnd(a);
                case LIVING_STATE -> livingState(a, b);
                case HAND -> handBegin(a);
                case HAND_END -> handEnd(a);
                default -> throw new IllegalArgumentException("no hook site " + site);
            }
            return false;
        } catch (ReflectiveOperationException e) {
            throw unwrapped(e);
        }
    }

    private void camera(Object camera) throws ReflectiveOperationException {
        Object pos = position.invoke(camera);
        frameIn[IN_YAW] = ((Number) yaw.invoke(camera)).doubleValue();
        frameIn[IN_PITCH] = ((Number) pitch.invoke(camera)).doubleValue();
        frameIn[IN_X] = vx.getDouble(pos);
        frameIn[IN_Y] = vy.getDouble(pos);
        frameIn[IN_Z] = vz.getDouble(pos);
        frameIn[IN_FOV] = ((Number) fov.invoke(camera)).doubleValue();
        boolean cameraDetached = (Boolean) detached.invoke(camera);
        lastCamera = camera;
        lastDetached = cameraDetached;
        double[] gates = Host.readGates();
        Eyes drawn = eyes;
        boolean stands = drawn != null && drawn.stand(frameIn, gates);
        double[] posed = stands ? drawn.standing : frameOut;
        applied = stands || Host.frame(frameIn, gates, frameOut);
        headYaw = posed[OUT_HEAD_YAW];
        headPitch = posed[OUT_HEAD_PITCH];
        turningPlayer = head && applied && posed[OUT_HEAD_APPLIES] != 0 && cameraDetached ? Paths.object(player) : null;
        if (!applied) return;
        Object q = rotation.get(camera);
        if (cleanRotation == null) cleanRotation = newQuaternion.newInstance(q);
        else quaternionSet.invoke(cleanRotation, q);
        setPosition.invoke(camera, posed[OUT_X], posed[OUT_Y], posed[OUT_Z]);
        setRotation.invoke(camera, (float) posed[OUT_YAW], (float) posed[OUT_PITCH]);
        // setRotation has marked the view matrices dirty and rebuilt the basis
        // from yaw and pitch, so the roll goes on the quaternion and the basis is
        // taken from it again, as the fleet mod does.
        rotateZ.invoke(q, (float) Math.toRadians(posed[OUT_ROLL_Z]));
        for (int i = 0; i < basis.length; i++) rotateVector.invoke(basisRest[i], q, basis[i].get(camera));
        // The camera maps view space to the world by its rotation, so a hand
        // drawn through conj(tracked) * clean points where the clean view did.
        if (viewToAim == null) viewToAim = newQuaternion.newInstance(q);
        else quaternionSet.invoke(viewToAim, q);
        quaternionMul.invoke(quaternionConjugate.invoke(viewToAim), cleanRotation);
        if (stands) drawn.handFrom(frameIn, parts(q), parts(viewToAim));
    }

    private double[] parts(Object q) throws IllegalAccessException {
        return new double[] {quaternionX.getFloat(q), quaternionY.getFloat(q), quaternionZ.getFloat(q), quaternionW.getFloat(q)};
    }

    private boolean handBegin(Object poseStack) throws ReflectiveOperationException {
        handPushed = false;
        if (!applied || viewToAim == null) return false;
        Eyes drawn = eyes;
        if (drawn != null && drawn.stands()) {
            // The hand is where the player's own would be, and is seen from each eye at its true size.
            posePush.invoke(poseStack);
            poseMove.invoke(poseStack, drawn.handX(), drawn.handY(), drawn.handZ());
            poseMul.invoke(poseStack, viewToAim);
            handPushed = true;
            return false;
        }
        // Both are vertical angles in degrees at the window's shape: the level is
        // projected at the camera's fov, the hand at its hudFov (GameRenderer
        // hands hudFov to hudProjection.setupPerspective before renderItemInHand).
        double ratio = handFovRatio(hudFov.getFloat(lastCamera), ((Number) fov.invoke(lastCamera)).doubleValue());
        double[] hand = handTurn(quaternionX.getFloat(viewToAim), quaternionY.getFloat(viewToAim), quaternionZ.getFloat(viewToAim),
                quaternionW.getFloat(viewToAim), ratio);
        if (handRotation == null) handRotation = newQuaternion.newInstance(viewToAim);
        quaternionSetComponents.invoke(handRotation, (float) hand[0], (float) hand[1], (float) hand[2], (float) hand[3]);
        posePush.invoke(poseStack);
        poseMul.invoke(poseStack, handRotation);
        handPushed = true;
        return false;
    }

    /** How many times as wide, in half-angle tangent, the hand's projection is as the level's. */
    static double handFovRatio(double handFovDeg, double levelFovDeg) {
        return Math.tan(Math.toRadians(handFovDeg) / 2) / Math.tan(Math.toRadians(levelFovDeg) / 2);
    }

    /**
     * The view-space rotation (x, y, z, w) to draw the hand through: `viewToAim`,
     * which takes the view's forward (-z) onto the clean aim, then the shortest arc
     * that scales the aim's two parts across the view by `ratio`, so a projection
     * that many times as wide as the level's puts it on the pixel the level's puts
     * the clean aim on (core's viewmodel::WeaponTurn, in the view's frame). With
     * the aim not in front of the view, `viewToAim` alone.
     */
    static double[] handTurn(double x, double y, double z, double w, double ratio) {
        double[] aim = rotate(x, y, z, w, 0, 0, -1);
        double[] q = {x, y, z, w};
        if (!(aim[2] < -0.05)) return q;
        double sx = aim[0] * ratio, sy = aim[1] * ratio, sz = aim[2];
        double n = Math.sqrt(sx * sx + sy * sy + sz * sz);
        double[] want = {sx / n, sy / n, sz / n};
        // The shortest arc from aim to want: axis aim x want, half the angle.
        double cx = aim[1] * want[2] - aim[2] * want[1], cy = aim[2] * want[0] - aim[0] * want[2],
                cz = aim[0] * want[1] - aim[1] * want[0];
        double aw = 1 + aim[0] * want[0] + aim[1] * want[1] + aim[2] * want[2];
        double an = Math.sqrt(cx * cx + cy * cy + cz * cz + aw * aw);
        cx /= an;
        cy /= an;
        cz /= an;
        aw /= an;
        // arc * viewToAim
        return new double[] {aw * x + cx * w + cy * z - cz * y, aw * y - cx * z + cy * w + cz * x,
                aw * z + cx * y - cy * x + cz * w, aw * w - cx * x - cy * y - cz * z};
    }

    /** Vector (vx, vy, vz) turned by the unit quaternion (x, y, z, w). */
    static double[] rotate(double x, double y, double z, double w, double vx, double vy, double vz) {
        double tx = 2 * (y * vz - z * vy), ty = 2 * (z * vx - x * vz), tz = 2 * (x * vy - y * vx);
        return new double[] {vx + w * tx + (y * tz - z * ty), vy + w * ty + (z * tx - x * tz), vz + w * tz + (x * ty - y * tx)};
    }

    private void handEnd(Object poseStack) throws ReflectiveOperationException {
        if (!handPushed) return;
        handPushed = false;
        posePop.invoke(poseStack);
    }

    /** The player's eye, the way they look, and how far off what they aim at is. */
    private double[] aim(Object mcPlayer) throws ReflectiveOperationException {
        float partial = (Float) partialTick.invoke(Paths.object(deltaTracker), true);
        Object from = eye.invoke(mcPlayer, partial), way = viewVector.invoke(mcPlayer, partial);
        double ex = vx.getDouble(from), ey = vy.getDouble(from), ez = vz.getDouble(from);
        double distance = reticleDistance;
        Object hit = Paths.object(hitResult);
        if (hit != null && hitType.invoke(hit) != miss) distance = distanceTo(hitLocation.invoke(hit), ex, ey, ez);
        return new double[] {ex, ey, ez, vx.getDouble(way), vy.getDouble(way), vz.getDouble(way), distance};
    }

    /** The headset's mark, where the game would have its crosshair, and the glass, which is there with the HUD off too. */
    private void aimMark() throws ReflectiveOperationException {
        boolean shown = crosshairShown;
        crosshairShown = false;
        Object mcPlayer = Paths.object(player);
        if (mcPlayer == null) return;
        double[] a = aim(mcPlayer);
        Host.eyesAim(a[0], a[1], a[2], a[3], a[4], a[5], a[6], shown);
    }

    /** True hides the crosshair: the aim point is off screen or behind the view. */
    private boolean crosshairBegin(Object graphics) throws ReflectiveOperationException {
        crosshairPushed = false;
        Eyes drawn = eyes;
        boolean stands = drawn != null && drawn.stands(), deep = drawn != null && drawn.deep();
        if (!(applied || deep) || lastCamera == null) return false;
        Object mcPlayer = Paths.object(player);
        if (mcPlayer == null) return false;
        if (stands) {
            // The headset has a mark of its own on what is aimed at (aimMark).
            crosshairShown = !lastDetached && drawn.hasCrosshair();
            return true;
        }
        double[] aim = aim(mcPlayer);
        double ex = aim[0], ey = aim[1], ez = aim[2], distance = aim[6];
        long now = System.nanoTime();
        double dt = lastCrosshairNanos == 0 ? FIRST_FRAME_SECONDS
                : Math.min(LONGEST_FRAME_SECONDS, (now - lastCrosshairNanos) / 1e9);
        lastCrosshairNanos = now;
        smoothedDistance += (distance - smoothedDistance) * (1 - Math.exp(-dt / CROSSHAIR_SMOOTHING_SECONDS));

        double ax = ex + aim[3] * smoothedDistance;
        double ay = ey + aim[4] * smoothedDistance;
        double az = ez + aim[5] * smoothedDistance;

        // Behind the tracked view the perspective divide folds the point back
        // onto the screen, somewhere convincing and wrong.
        Object renderer = Paths.object(gameRenderer);
        Object camPos = position.invoke(lastCamera);
        Object forward = basis[0].get(lastCamera);
        float fx = vector3fX.getFloat(forward), fy = vector3fY.getFloat(forward), fz = vector3fZ.getFloat(forward);
        double tx = ax - vx.getDouble(camPos), ty = ay - vy.getDouble(camPos), tz = az - vz.getDouble(camPos);
        double ahead = tx * fx + ty * fy + tz * fz;
        if (ahead <= 0) return true;

        Object ndc = project.invoke(renderer, vec3.newInstance(ax, ay, az));
        double nx = vx.getDouble(ndc), ny = vy.getDouble(ndc);
        if (Math.abs(nx) > 1 || Math.abs(ny) > 1) return true;
        if (deep) Host.eyesCrosshair(0.5 + nx * 0.5, 0.5 - ny * 0.5, ahead);
        if (!applied) return false;
        Object w = Paths.object(window);
        int width = (Integer) guiWidth.invoke(w);
        int height = (Integer) guiHeight.invoke(w);
        Object stack = graphicsPose.invoke(graphics);
        matrixPush.invoke(stack);
        matrixTranslate.invoke(stack, (float) (nx * 0.5 * width), (float) (-ny * 0.5 * height));
        crosshairPushed = true;
        return false;
    }

    private void crosshairEnd(Object graphics) throws ReflectiveOperationException {
        if (!crosshairPushed) return;
        crosshairPushed = false;
        matrixPop.invoke(graphicsPose.invoke(graphics));
    }

    /**
     * Third person: the player's own head turns with the tracked head, in the
     * render state only. The entity's rotation is the aim, and it is what the
     * server is sent.
     */
    private void livingState(Object entity, Object state) throws ReflectiveOperationException {
        if (turningPlayer == null || entity != turningPlayer) return;
        double yawTurn = clamp(headYaw * headMultiplier, -headYawLimit, headYawLimit);
        double up = clamp(headPitch * headMultiplier, -headDownLimit, headUpLimit);
        stateYaw.setFloat(state, (float) (stateYaw.getFloat(state) + yawTurn));
        statePitch.setFloat(state, (float) clamp(statePitch.getFloat(state) - up, -90, 90));
    }

    @Override
    public double clip(double sx, double sy, double sz, double ex, double ey, double ez) {
        try {
            Object world = Paths.object(level);
            Object entity = Paths.object(player);
            if (world == null || entity == null) return Double.NaN;
            Object from = vec3.newInstance(sx, sy, sz);
            Object context = clipContext.newInstance(from, vec3.newInstance(ex, ey, ez), clipBlock, clipFluid, entity);
            Object hit = clip.invoke(world, context);
            if (hitType.invoke(hit) == miss) return -1;
            return distanceTo(hitLocation.invoke(hit), sx, sy, sz);
        } catch (ReflectiveOperationException e) {
            throw unwrapped(e);
        }
    }

    @Override
    public void stopped(Throwable why) {
        if (eyes != null) eyes.stop(why);
    }

    /** Metres from (x, y, z) to `at`, one of the game's Vec3. */
    private double distanceTo(Object at, double x, double y, double z) throws IllegalAccessException {
        double dx = vx.getDouble(at) - x, dy = vy.getDouble(at) - y, dz = vz.getDouble(at) - z;
        return Math.sqrt(dx * dx + dy * dy + dz * dz);
    }

    /** What the game's method threw, rather than the reflection wrapper round it. */
    private static IllegalStateException unwrapped(ReflectiveOperationException e) {
        return new IllegalStateException(e.getCause() != null ? e.getCause() : e);
    }

    private static double clamp(double v, double lo, double hi) {
        return v < lo ? lo : v > hi ? hi : v;
    }
}
