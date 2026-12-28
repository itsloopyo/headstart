// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

package uht.java;

import java.lang.reflect.Field;
import java.lang.reflect.Method;

/** What Minecraft has asked the graphics card for since it last sent it something. */
final class Batch {
    private final Method endCommands, newSubmission, sendSubmission, barrier, endBuffer, beginUploads, newBlock, push, pop;
    private final Field submission, memory, uploads, blocks;

    /** The packages of the game's Vulkan classes, and of LWJGL's own and its memory stack. */
    Batch(Members m, String game, String vulkan, String system) {
        Class<?> encoder = m.type(game + "VulkanCommandEncoder"), stack = m.type(system + "MemoryStack");
        String commands = vulkan + "VkCommandBuffer";
        submission = m.field(encoder, "submissionBuilder");
        memory = m.field(encoder, "transientMemory");
        endCommands = m.method(encoder, "endCommandBuffer()");
        barrier = m.method(encoder, "memoryBarrier(" + commands + "," + system + "MemoryStack)");
        newSubmission = m.method(m.type(game + "VulkanQueue"), "beginSubmit()");
        sendSubmission = m.method(m.type(game + "VulkanQueue$Submission"), "close()");
        uploads = m.field(m.type(game + "VulkanTransientMemory"), "commandBuffer");
        blocks = m.field(m.type(game + "VulkanTransientMemory"), "gpuMappedBlockAllocator");
        newBlock = blocks == null ? null : m.method(blocks.getType(), "rotate()");
        beginUploads = m.method(m.type(game + "VulkanTransientMemory"), "beginSubmit()");
        endBuffer = m.method(m.type(vulkan + "VK12"), "vkEndCommandBuffer(" + commands + ")");
        push = m.method(stack, "stackPush()");
        pop = m.method(stack, "close()");
    }

    /**
     * Sends it without the game's own submit, which would count it as a frame, and wait at the end of this one for the
     * card to have drawn the world of this same frame.
     *
     * The first commands of a batch are the game's small uploads, which it goes on writing until its submit. They are
     * closed here as that closes them, and the next batch has new ones. The memory they are in stays the game's until
     * its own submit. Of the blocks it writes straight into, each is copied to the card once, so the next batch has a new
     * one of those as well.
     */
    void send(Object encoder, Object queue) throws ReflectiveOperationException {
        endCommands.invoke(encoder);
        Object its = memory.get(encoder), written = uploads.get(its), stack = push.invoke(null);
        try {
            barrier.invoke(null, written, stack);
        } finally {
            pop.invoke(stack);
        }
        int ended = (Integer) endBuffer.invoke(null, written);
        if (ended != 0) throw new IllegalStateException("vkEndCommandBuffer (the game's uploads) gave " + ended);
        Object next = newSubmission.invoke(queue), full = submission.get(encoder);
        submission.set(encoder, next);
        newBlock.invoke(blocks.get(its));
        uploads.set(its, null);
        beginUploads.invoke(its);
        sendSubmission.invoke(full);
    }
}
