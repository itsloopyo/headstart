// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

package uht.java;

import java.util.ArrayList;
import java.util.List;

/** Vulkan's rules for a batch of commands, under the names Batch looks for. */
final class FakeVulkan {
    static int stacks;

    static final class VkCommandBuffer {
        boolean ended, barred;
        int commands;
    }

    static final class VK12 {
        static int vkEndCommandBuffer(VkCommandBuffer b) {
            if (b.ended) throw new IllegalStateException("ended twice");
            b.ended = true;
            return 0;
        }
    }

    static final class MemoryStack implements AutoCloseable {
        static MemoryStack stackPush() {
            stacks++;
            return new MemoryStack();
        }

        @Override
        public void close() {
            stacks--;
        }
    }

    static final class VulkanQueue {
        final List<VkCommandBuffer> sent = new ArrayList<>();

        Submission beginSubmit() {
            return new Submission();
        }

        final class Submission {
            final List<VkCommandBuffer> buffers = new ArrayList<>();

            void close() {
                for (VkCommandBuffer b : buffers) {
                    if (!b.ended) throw new IllegalStateException("sent while it was still being written");
                }
                sent.addAll(buffers);
            }
        }
    }

    static final class Blocks {
        VkCommandBuffer copiedBy;

        Runnable rotate() {
            copiedBy = null;
            return () -> {
                throw new IllegalStateException("freed before the game's own submit");
            };
        }
    }

    static final class VulkanTransientMemory {
        final Blocks gpuMappedBlockAllocator = new Blocks();
        final VulkanCommandEncoder encoder;
        VkCommandBuffer commandBuffer;

        VulkanTransientMemory(VulkanCommandEncoder encoder) {
            this.encoder = encoder;
        }

        void beginSubmit() {
            if (commandBuffer != null) throw new IllegalStateException("the last uploads are still open");
            commandBuffer = new VkCommandBuffer();
            encoder.execute(commandBuffer);
        }

        /** The commands that bring what is written now to the card: those the block was first used with. */
        VkCommandBuffer map() {
            if (gpuMappedBlockAllocator.copiedBy == null) {
                upload();
                gpuMappedBlockAllocator.copiedBy = commandBuffer;
            }
            return gpuMappedBlockAllocator.copiedBy;
        }

        void upload() {
            if (commandBuffer.ended) throw new IllegalStateException("written after its end");
            commandBuffer.commands++;
        }
    }

    static final class VulkanCommandEncoder {
        final VulkanQueue queue = new VulkanQueue();
        final VulkanTransientMemory transientMemory = new VulkanTransientMemory(this);
        VulkanQueue.Submission submissionBuilder = queue.beginSubmit();
        VkCommandBuffer drawing;

        VulkanCommandEncoder() {
            transientMemory.beginSubmit();
        }

        void draw() {
            if (drawing == null) drawing = new VkCommandBuffer();
            drawing.commands++;
        }

        void execute(VkCommandBuffer b) {
            submissionBuilder.buffers.add(b);
        }

        private void endCommandBuffer() {
            if (drawing == null) return;
            VK12.vkEndCommandBuffer(drawing);
            execute(drawing);
            drawing = null;
        }

        static void memoryBarrier(VkCommandBuffer b, MemoryStack stack) {
            if (b.ended) throw new IllegalStateException("written after its end");
            b.barred = true;
        }
    }
}
