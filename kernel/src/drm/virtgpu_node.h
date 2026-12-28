#ifndef KERNEL_DRM_VIRTGPU_NODE_H
#define KERNEL_DRM_VIRTGPU_NODE_H

/* Mount the hidden DRM/VirtGPU render-node namespace. The Linux open path
 * currently recognizes the render node name explicitly; VFS discovery is
 * enabled only after context/execbuffer and PRIME support are complete. */
int virtgpu_node_mount(void);

#endif
