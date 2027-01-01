# Recluse Render API

## Vulkan descriptor layouts and tables

Create a descriptor layout with `Device::createDescriptorLayout` and pass the
returned handle as `PipelineDescription::layoutHandle`. The device copies the
entries; the layout handle may be freed after pipeline creation. An empty
layout is supported. The legacy `PipelineDescription::layout` array remains
available when no handle is supplied.

Each entry describes one shader binding. `space` is the Vulkan descriptor set
number. Within each space, entries are processed in their original order: the
binding number is the current offset plus the entry's `offset`; the current
offset then advances by `offset + numDescriptors`. `numDescriptors` is the
size of that binding's descriptor array. Missing sets are represented by empty
set layouts.

Bind a pipeline before binding tables. Pass arrays of `ResourceView` to
`bindResourceTable` and arrays of `SamplerId` to `bindSamplerTable`. Each array
contains the corresponding non-sampler or sampler entries, respectively, in
layout order and then array-element order. Both table kinds can contribute to
the same descriptor set. A table bind copies the array, so changing the input
array does not alter earlier draws or dispatches. Views and samplers themselves
must remain alive until CPU-side encoding and all GPU uses have completed.
Pipeline changes preserve compatible set bindings where their view types and
dimensions also match; other entries must be rebound.

For example, a uniform buffer at set 0, binding 0 can be used as follows
(error checks and resource-state transitions are abbreviated):

```cpp
DescriptorTableLayout entry = {
    DescriptorType_ConstantBuffer, ResourceViewDimension_Buffer, 0, 0, 1
};
DescriptorLayoutHandle layout = device->createDescriptorLayout(&entry, 1);
PipelineDescription pipelineDescription(PipelineType_Compute);
pipelineDescription.layoutHandle = layout;
pipelineDescription.info.compute.cs = computeShader;
Pipeline pipeline = device->createPipeline(pipelineDescription);

ResourceView views[] = { uniformBuffer->asCbv(0, bufferSize) };
commandList.bindPipeline(&pipeline);
commandList.bindResourceTable(views, sizeof(views));
commandList.dispatch(1, 1, 1);
```

Free the layout handle after creating the pipeline if it is no longer needed.
Keep the pipeline and referenced resources alive until their command lists have
finished encoding and the GPU has finished using them. Queue submissions that
depend on one another also need explicit synchronization; frame retirement
does not establish cross-queue execution or memory dependencies.

The Vulkan implementation supports uniform and storage buffers, sampled and
storage 2D images, and separate samplers. Transition images to the appropriate
resource state before use; binding descriptors does not perform transitions.
Buffers can use device-local or coherent host-visible memory. Initial buffer
data requires host-visible memory. Textures currently have one mip level and
cannot be initialized or read back through the resource API. Cubic filtering,
anisotropic sampling, and several image dimensions are not yet supported.

For indexed drawing, create buffers with `ResourceUsage_VertexBuffer` and
`ResourceUsage_IndexBuffer`, bind them with `bindVertexBuffer` and
`bindIndexBuffer`, and call `drawIndexedInstanced`. Vulkan supports 16- and
32-bit indices; buffers and their contents must remain valid until encoding and
GPU use finish. Set vertex input attributes in the graphics pipeline and apply
resource-state transitions where required.

The `VulkanPipelineTest.RotatingIndexedBox` test displays a depth-tested rotating box for
three seconds and checks indexed draws and depth occlusion with offscreen GPU readback. Run
it with `RecluseRenderApiTest.exe --gtest_filter=VulkanPipelineTest.RotatingIndexedBox`.
It requires Vulkan and a working window system. Vulkan depth-stencil clears must be
recorded in a primary command list after binding the depth-stencil attachment; clears
in render-pass-continuation bundles are not supported.

For independently owned immutable tables, create a `PersistentResourceTable`
or `PersistentSamplerTable` from a layout handle and the ordered entries, then
pass the handle to the matching command-list bind overload. Creation copies the
entries and the layout metadata; the original layout handle can then be freed.
The pipeline must use the same complete layout, including entry order. The
Vulkan backend caches immutable descriptor sets when all nonempty tables are
persistent; mixed transient/persistent bindings use frame-local sets.

Keep a persistent table alive until all command lists referring to it have been
encoded and their frames submitted. Freeing a table waits for GPU completion;
resources and samplers cannot be freed while referenced by a persistent table.
Swapchain views cannot be stored in persistent tables. Externally synchronize
creation and destruction of tables, resources, samplers and submissions.

Static command lists are re-encoded for each submission. Ordinary table snapshots
live in command-list storage; the `Instance_Static` flag does **not** create an
independently owned persistent table. Frame resources are recycled after every
submission belonging to that frame has completed, including submissions to
different queues. Applications must not reset a command list
while it is being encoded, or destroy a referenced resource or sampler before
encoding has finished. Resource and sampler destruction waits for GPU work.
Submit each frame handle with `processFrame` in recording order before reusing
its frame slot or freeing its frame process, and do not retain a handle after
the slot is recycled.
Keep a swapchain alive until all frames referring to it have been submitted.
If a GPU queue submission or required end-of-frame encoding fails, resource-state
tracking may already reflect commands that did not execute. The device rejects
further frame encoding and submission; destroy and recreate it.