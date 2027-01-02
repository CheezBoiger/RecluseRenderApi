# Recluse Render API

## Quick start: a Vulkan compute dispatch

This Windows example creates a device and submits one compute workgroup without a
window or swapchain. The shader deliberately does nothing: a successful run
prints `Dispatch complete`, but produces no GPU output.

You need a Vulkan-capable device and driver, the Vulkan SDK (for `glslc`), and a
built RecluseFramework and RecluseRenderApi. Configure this repository with
CMake's `RECLUSE_FRAMEWORK_PATH` and `RECLUSE_FRAMEWORK_BUILD_PATH` pointing to
the framework source and build directories. Build the `RecluseRenderApi` and
`RecluseVulkan` targets. For a console application, add these include paths:

- This repository's `Include` and `Recluse\Build\Include\RecluseRenderApi`.
- The framework source's `Include` and the framework build's
  `Include\RecluseFramework`.

Link `RecluseRenderApi.lib` and `RecluseFramework.lib`. Place
`RecluseRenderApi.dll`, `RecluseVulkan.dll`, and `RecluseFramework.dll` next to
the executable (or on its DLL search path), using matching build configurations.
`Context::create` loads the Vulkan backend DLL at runtime.

1. Save this shader as `hello.comp`:

   ```glsl
   #version 450
   layout(local_size_x = 1, local_size_y = 1, local_size_z = 1) in;
   void main() {}
   ```

2. Generate a C array initializer containing SPIR-V. For example, from the
   shader's directory in PowerShell:

   ```powershell
   & "$env:VULKAN_SDK\Bin\glslc.exe" --target-env=vulkan1.2 -mfmt=c hello.comp -o hello.inc
   ```

3. Save the following as `main.cpp` next to `hello.inc`, build it as the console
   application described above, and run it:

   ```cpp
   #include <Recluse/RenderApi/Context.hpp>
   #include <cstdint>
   #include <iostream>
   #include <vector>

   using namespace Recluse;
   using namespace Recluse::RenderApi;

   const uint32_t shaderCode[] =
   #include "hello.inc"
   ;

   int main()
   {
       Context* context = nullptr;
       Adapter* adapter = nullptr;
       Device* device = nullptr;
       FrameProcess* frames = nullptr;
       Pipeline pipeline;

       auto check = [](ResultCode result, const char* operation) {
           if (result == RecluseResult_Ok) return true;
           std::cerr << operation << " failed: " << static_cast<int>(result) << '\n';
           return false;
       };
       auto fail = [](const char* message) {
           std::cerr << message << '\n';
           return false;
       };

       bool ok = [&]() {
           Context::Description contextDesc = {};
           contextDesc.applicationName = "ComputeQuickStart";
           contextDesc.engineName = "Recluse";
           context = Context::create(Api::Vulkan, contextDesc);
           if (!context || !context->isValid()) return fail("Vulkan context creation failed");

           const u32 count = context->enumerateAdapterInformation(nullptr, 0);
           if (!count) return fail("No Vulkan adapters found");
           std::vector<Adapter::Information> adapters(count);
           if (!context->enumerateAdapterInformation(adapters.data(), count))
               return fail("Adapter enumeration failed");
           adapter = context->createAdapter(adapters[0].index);
           if (!adapter) return fail("Adapter creation failed");

           CommandQueueType queue = CommandQueueType_Compute;
           Device::Description deviceDesc = {};
           deviceDesc.queueTypes = &queue;
           deviceDesc.queueTypeCount = 1;
           device = adapter->createDevice(deviceDesc);
           if (!device) return fail("Compute device creation failed");

           PipelineDescription pipelineDesc(PipelineType_Compute);
           pipelineDesc.info.compute.cs.byteCode = reinterpret_cast<const char*>(shaderCode);
           pipelineDesc.info.compute.cs.byteCodeSizeBytes = static_cast<U32>(sizeof(shaderCode));
           pipelineDesc.info.compute.cs.entryPoint = "main";
           pipeline = device->createPipeline(pipelineDesc);
           if (!pipeline.isValid()) return fail("Compute pipeline creation failed");

           FrameProcess::Description frameDesc = {};
           frameDesc.maxFramesInFlight = 1;
           frameDesc.numCommandListJobThreads = 1;
           frames = device->createFrameProcess(frameDesc);
           if (!frames) return fail("Frame process creation failed");

           memory_arena arena(R_MB(16));
           CommandList list(arena);
           list.begin();
           list.bindPipeline(pipeline);
           list.dispatch(1, 1, 1);
           list.end();

           CommandList* lists[] = { &list };
           frames->beginFrame({});
           const ResultCode submitted = frames->submitCommandLists(CommandQueueType_Compute, lists, 1);
           const ResultCode processed = device->processFrame(frames->endFrame());
           const ResultCode idle = frames->waitIdle();
           bool success = check(submitted, "submitCommandLists");
           success = check(processed, "processFrame") && success;
           success = check(idle, "waitIdle") && success;
           return success;
       }();

       if (pipeline.isValid()) ok = check(device->freePipeline(pipeline), "freePipeline") && ok;
       if (frames) ok = check(device->freeFrameProcess(frames), "freeFrameProcess") && ok;
       if (device) ok = check(adapter->freeDevice(device), "freeDevice") && ok;
       if (adapter) ok = check(context->freeAdapter(adapter), "freeAdapter") && ok;
       if (context) ok = check(Context::free(context), "Context::free") && ok;
       if (ok) std::cout << "Dispatch complete\n";
       return ok ? 0 : 1;
   }
   ```

The first adapter is selected for simplicity; device creation can fail if it
cannot provide a compute queue. `dispatch(1, 1, 1)` specifies workgroup counts,
not individual thread counts; the shader's `local_size` specifies the threads
per workgroup. The command list and its arena stay alive through submission and
GPU completion. For useful work, add resources and shader bindings as described
below, and wait for GPU completion before reading results or freeing resources.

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
commandList.bindPipeline(pipeline);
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
are initialized and read back by copying through buffers. Cubic filtering,
anisotropic sampling, and several image dimensions are not yet supported.

A cubemap is a square 2D texture with at least six array layers, ordered +X, -X,
+Y, -Y, +Z, -Z. Copying a buffer to it fills the layers from tightly packed data.
Create a `ResourceViewDimension_Cube` shader resource view with an
`arrayLayerCount` of six to sample it. Cube array views are not yet supported.

## Vulkan memory

Buffers and images are suballocated from shared `VkDeviceMemory` blocks, which
keeps applications well below `maxMemoryAllocationCount`. Each memory type has
separate buffer and image blocks, managed by the RecluseFramework buddy
allocator (256 MB for GPU-only memory, 64 MB for host-visible memory, smaller
for small heaps). Large resources, and those for which the driver asks for it,
get a dedicated allocation. Buddy allocation rounds sizes up to a power of two.
Host-visible blocks stay persistently mapped.

On a Vulkan device created with ray tracing enabled,
`ResourceUsage_AccelerationStructureBuildInput` creates a buffer with the
device-address and build-input usage required for acceleration-structure
builds. Such buffers use separate address-capable memory blocks (or dedicated
allocations). The usage is rejected when ray tracing is disabled.

Host-visible memory is always coherent, so no flushing or invalidation is
needed. To read what the GPU wrote, wait for the frame to finish before reading
the mapped pointer. The backend records the barrier which makes those writes
visible to the host.

`freeResource` may be called during rendering and does not stall. The resource
is destroyed once every frame begun before the call has finished on the GPU.
It can still be used while encoding those frames, but not in later ones.

For data that lives for a single frame, the Vulkan backend provides
`VulkanFrameProcess::allocateTransient`, a linear allocator over mapped buffers
which is reset when the frame slot is reused. It returns a native `VkBuffer` and
offset, and is not yet exposed through the renderer API.

## Per-draw constants

`CommandList::allocateConstantBuffer` allocates constants from command list
memory and returns a view to put in a resource table. No buffer resource needs
to be created or freed:

```cpp
void* data = nullptr;
ResourceView constants = list.allocateConstantBuffer(sizeof(Constants), &data);
*static_cast<Constants*>(data) = values;
```

The Vulkan encoder copies the contents to transient memory at submission, so
finish writing before `submitCommandLists`. The view can only be used in resource
tables bound by the list (or bundle) which allocated it, and not in persistent
tables. The data counts against the command list's `resourceSizeBytes`.

## Copying resources

To fill device-only buffers and textures, create a buffer with
`ResourceMemoryUsage_Staging`, write to it, and copy from it. `copyResource`
copies buffer to buffer, image to image (same size and format), or between a
buffer and an image, with tightly packed image data. `copyBuffer` copies a byte
range. Combined depth-stencil and swapchain images are not supported.

- `Device::copyBuffer` and `Device::copyResource` need no command list, handle
  resource states, and wait for the GPU, which suits loading. The resources must
  not be in use by the GPU or by frames which are still to be processed. Do not
  call them while another thread waits for the device to become idle.
- `CommandList::copyBuffer` and `CommandList::copyResource` copy during a frame
  without stalling. Transition the source to `ResourceState_CopySource` and the
  destination to `ResourceState_CopyDestination` first, and keep the staging
  buffer until the frame is processed (`freeResource` already defers destruction).

For indexed drawing, create buffers with `ResourceUsage_VertexBuffer` and
`ResourceUsage_IndexBuffer`, bind them with `bindVertexBuffer` and
`bindIndexBuffer`, and call `drawIndexedInstanced`. Vulkan supports 16- and
32-bit indices; buffers and their contents must remain valid until encoding and
GPU use finish. Set vertex input attributes in the graphics pipeline and apply
resource-state transitions where required.

For Vulkan ray generation, enable ray tracing on the device, bind a ray-tracing
pipeline and its resource tables, transition resources, and call `dispatchRays` on
a compute-capable queue. The pipeline owns a shader binding table with one raygen
record and optional single miss and hit records matching its shader description.
Keep the pipeline and referenced resources alive until GPU use completes. Multiple shader
records and callable shaders are not currently exposed by the renderer API.

### Acceleration structures

With ray tracing enabled, create a BLAS from one or more
`AccelerationStructureTriangles` descriptions and create a TLAS with an instance
capacity. Record their builds on a primary graphics or compute command list
outside a render pass. The BLAS build must precede the TLAS build, and the TLAS
build must precede ray dispatch. Bind the TLAS `asView()` as a
`DescriptorType_ShaderResource` with dimension
`ResourceViewDimension_RayTraceAccelerationStructure`, using either normal or
persistent resource tables. BLASes cannot be bound as shader resources.

For example (error handling and the ray pipeline setup are omitted):

```cpp
AccelerationStructureTriangles triangles = {};
triangles.vertices = vertexBuffer; // Created with AccelerationStructureBuildInput usage.
triangles.vertexStrideBytes = 12;
triangles.vertexCount = vertexCount;
triangles.flags = AccelerationStructureGeometryFlags_Opaque;

AccelerationStructureDescription bottom = {};
bottom.flags = AccelerationStructureBuildFlags_AllowUpdate;
bottom.geometries = &triangles;
bottom.geometryCount = 1;
AccelerationStructure* blas = device->createAccelerationStructure(bottom);

AccelerationStructureDescription top = {};
top.type = AccelerationStructureType_TopLevel;
top.flags = AccelerationStructureBuildFlags_AllowUpdate;
top.maxInstanceCount = 1;
AccelerationStructure* tlas = device->createAccelerationStructure(top);

AccelerationStructureInstance instance = {};
instance.bottomLevel = blas;
instance.transform[0][0] = instance.transform[1][1] = instance.transform[2][2] = 1.0f;
instance.instanceId = 1;
commandList.buildBottomLevelAccelerationStructure(blas, &triangles, 1);
commandList.buildTopLevelAccelerationStructure(tlas, &instance, 1);
ResourceView views[] = {tlas->asView()};
commandList.bindPipeline(rayPipeline);
commandList.bindResourceTable(views, sizeof(views));
commandList.dispatchRays(width, height, 1);
```

Geometry buffers must have `ResourceUsage_AccelerationStructureBuildInput`.
Vulkan currently supports `ResourceFormat_R32G32B32_Float` positions, a
four-byte-aligned stride of at least 12 bytes, and either non-indexed triangles
or 16- or 32-bit indices. Counts must form complete triangles; indexed values
must be less than the supplied vertex count. Offsets and ranges must fit their
buffers and meet element alignment requirements. Creation fixes geometry order,
format, stride, index mode, flags, and maximum counts. Rebuilds can use smaller
counts within those capacities.

TLAS instances use a row-major 3x4 object-to-world transform, a BLAS reference,
an 8-bit visibility mask, a 24-bit instance ID and hit-group offset, and instance
flags. Each instance must refer to a built BLAS on the same device. The instance
array and geometry descriptions are copied into command-list storage when
recorded; buffers, structures and views remain caller-owned.
Builds currently require at least one geometry or instance.

Set `AccelerationStructureBuildFlags_AllowUpdate` at creation to permit in-place
updates. An update requires an earlier successful build and must preserve the
geometry count and ordering, primitive counts, vertex counts, formats, flags,
and index buffers and offsets; the indexed topology and index contents must not
change. A TLAS update must preserve the instance count and active/inactive status.
Rebuild instead when these conditions are not met. If BLAS contents change,
update or rebuild dependent TLASes before tracing them.

The backend allocates frame-owned instance upload and scratch buffers and inserts
build dependencies within a queue, including BLAS-to-TLAS and build-to-ray
barriers. This does not synchronize different queues: callers must establish
cross-queue execution and memory dependencies. A BLAS built in one list cannot
be first consumed by a different list in the same `submitCommandLists` call;
record dependent builds in one list or submit them separately in order.
Do not write input buffers concurrently with GPU reads or update a structure
while earlier GPU work uses it. Keep each BLAS alive for as long as any TLAS
that references it may be used, and keep all inputs, structures, views, and
tables alive through command encoding and GPU completion. Freeing a Vulkan
acceleration structure is rejected while a frame is in flight or a persistent
table references its view. Other backends report unsupported.

`VulkanAccelerationInputTest.BuildsBindsAndUpdatesTriangleScene` exercises
construction, table binding, tracing, and in-place updates. Its shader arrays
can be regenerated with `glslc --target-env=vulkan1.1 --target-spv=spv1.4 -mfmt=c`
for `AccelerationStructureTest.rgen`, `.rmiss`, and `.rchit`.

`VulkanPipelineTest.RayTracedPrimitivesCastShadows` builds indexed box, sphere,
torus, and plane BLASes, instances them in a TLAS, and displays a ray-traced
Phong-lit scene. The six mesh instances move and rotate while the plane stays
fixed; the test updates the TLAS and traces the scene each frame. It reads back
hit IDs and pixels to verify object and shadow movement and that removing the
objects removes their shadows. It requires a working window system, Vulkan
validation, and ray-tracing support. Run it with
`RecluseRenderApiTest.exe --gtest_filter=VulkanPipelineTest.RayTracedPrimitivesCastShadows`.
Regenerate `RaySceneRgen.inc`, `RaySceneRmiss.inc`, and `RaySceneRchit.inc` from
the corresponding `RayScene` shader sources using the same `glslc` options above.

The `VulkanPipelineTest.RotatingIndexedBox` test displays a depth-tested rotating box for
three seconds and checks indexed draws and depth occlusion with offscreen GPU readback. Run
it with `RecluseRenderApiTest.exe --gtest_filter=VulkanPipelineTest.RotatingIndexedBox`.
The `VulkanPipelineTest.RotatingMeshBox` variant uses a task (amplification) shader,
mesh shader, and `dispatchMesh` instead of indexed drawing, and performs the same
readback and depth checks. It requires `VK_EXT_mesh_shader` with both task and mesh
shader support; unsupported devices skip the test. `VulkanPipelineTest.RotatingRayTracedBox`
uses a Vulkan ray-generation pipeline to intersect the box analytically, verifies hit,
miss, nearest-face and rotation results by readback, and displays the result. The ray
shader uses no acceleration structure or hit/miss shaders. The test records
`dispatchRays` through the render API; Vulkan owns the shader binding table with the
pipeline. The test waits for GPU work between frames for simplicity, not as a real-time rendering
pattern. It requires Vulkan ray tracing pipeline support. All three tests require a working
window system and Vulkan validation. Vulkan depth-stencil clears must be recorded in
a primary command list after binding the depth-stencil attachment; clears in
render-pass-continuation bundles are not supported.

`VulkanPipelineTest.StaticBundlesAnimateShadowedPrimitives` records three static
mesh bundles (four boxes, four spheres, and four tori) for each pass, plus a plane
bundle for the lit pass. It updates bundle-local constants without re-recording
the bundles, renders a depth-only directional-light shadow map, and samples it
with 3x3 PCF in the Phong-lit scene. The test checks each mesh bundle's contribution,
shadows on the plane, and changes in both the scene and shadow map as meshes move,
then displays the animation for three seconds. It uses two sets of bundles and
depth images for two frames in flight. Run it with
`RecluseRenderApiTest.exe --gtest_filter=VulkanPipelineTest.StaticBundlesAnimateShadowedPrimitives`.
Like the other visual tests, it requires a window system and Vulkan validation.

The scene's embedded shader arrays are regenerated from the test shader directory:

```powershell
glslc "--target-env=vulkan1.2" -mfmt=c StaticBundleScene.vert -o StaticBundleSceneVert.inc
glslc "--target-env=vulkan1.2" -DSHADOW_PASS -mfmt=c StaticBundleScene.vert -o StaticBundleShadowVert.inc
glslc "--target-env=vulkan1.2" -mfmt=c StaticBundleScene.frag -o StaticBundleSceneFrag.inc
```

`VulkanPipelineTest.ComputeMandelbrotZoomsInAndOut` draws the Mandelbrot set
into a storage image with a compute shader. It compares readbacks of the full set
and a 5000x magnification against a CPU reference, checks that zooming back out
restores the first image, then animates four seconds of zooming in and four of
zooming out. 5000x is close to the limit of single-precision coordinates.
Regenerate its shader array from the test shader directory:

```powershell
glslc "--target-env=vulkan1.2" -mfmt=c Mandelbrot.comp -o MandelbrotComp.inc
```

`VulkanPipelineTest.RayTracedAnimatedTorusRefraction` traces a spinning glass
torus above a checkered plane, following refraction, total internal reflection,
and Fresnel reflection from the ray-generation shader. It checks that glass with
an index of refraction of one is invisible, and that real glass distorts the
plane seen through it. It requires ray-tracing support.

`VulkanPipelineTest.EnvironmentMappedAnimatedTorus` draws the same scene with
the graphics pipeline: a cubemap skybox, a mirrored torus, and a partially
reflective plane. The procedural cubemap gives each face its own color, and
sampled pixels are compared with a CPU reference. Both tests display three
seconds of animation and require a window system and Vulkan validation.
Regenerate their shader arrays from the test shader directory:

```powershell
glslc --target-env=vulkan1.1 "--target-spv=spv1.4" -mfmt=c RefractionScene.rgen -o RefractionSceneRgen.inc
glslc --target-env=vulkan1.1 "--target-spv=spv1.4" -mfmt=c RefractionScene.rchit -o RefractionSceneRchit.inc
glslc "--target-env=vulkan1.2" -mfmt=c EnvironmentMap.vert -o EnvironmentMapVert.inc
glslc "--target-env=vulkan1.2" -mfmt=c EnvironmentMap.frag -o EnvironmentMapFrag.inc
glslc "--target-env=vulkan1.2" -mfmt=c EnvironmentSky.frag -o EnvironmentSkyFrag.inc
```

## Async compute

Work submitted with `CommandQueueType_Compute` may run in parallel with graphics
work. Queues are not synchronized implicitly. Call
`FrameProcess::waitForQueue(waitingQueue, signalingQueue)` between `beginFrame` and
`endFrame` to make command lists submitted to `waitingQueue` after the call wait, on
the GPU, for command lists submitted to `signalingQueue` before it. This is needed
in each direction in which a resource passes between queues. On a compute-only
queue, barriers drop graphics pipeline stages; the queue wait covers the
dependency on that work. Swapchain images should only be used on the graphics queue.

`VulkanPipelineTest.AsyncComputeSynchronizesWithGraphicsQueue` passes an image from
graphics to compute and back three times in one frame, verifies the results by
readback, then animates with two frames in flight and no CPU waits.

For independently owned immutable tables, create a `PersistentResourceTable`
or `PersistentSamplerTable` from a layout handle and the ordered entries, then
pass the handle to the matching command-list bind overload. Creation copies the
entries and the layout metadata; the original layout handle can then be freed.
The pipeline must use the same complete layout, including entry order. The
Vulkan backend caches immutable descriptor sets when all nonempty tables are
persistent; mixed transient/persistent bindings use frame-local sets. Persistent
sets share device-owned, individually freeable descriptor pools, grown in batches
when existing pools run out of capacity or become fragmented. Freeing a table frees
only its cached sets after GPU completion; unrelated cached sets remain valid.
Persistent pools are not reset with frame-local transient pools and are destroyed
at device release.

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
while it is being encoded, or destroy a referenced sampler before
encoding has finished. Sampler destruction waits for GPU work. Resource
destruction does not wait: see [Vulkan memory](#vulkan-memory).
Submit each frame handle with `processFrame` in recording order before reusing
its frame slot or freeing its frame process, and do not retain a handle after
the slot is recycled.
Keep a swapchain alive until all frames referring to it have been submitted.
If a GPU queue submission or required end-of-frame encoding fails, resource-state
tracking may already reflect commands that did not execute. The device rejects
further frame encoding and submission; destroy and recreate it.

## HDR output

HDR discovery, format selection, and metadata validation use the backend-neutral
`Device` and `Swapchain` APIs. No native surface, extension entry point, or backend
cast is required by applications:

```cpp
Swapchain::Capabilities capabilities;
ResultCode result = device->querySwapchainCapabilities(window->getNativeHandle(), capabilities);
if (result == RecluseResult_Ok) {
    // capabilities.formats contains renderable ResourceFormat/ColorSpace pairs.
    // capabilities.supportsHdrMetadata indicates HDR10 metadata availability.
}
```

Pass the intended resource usage as the optional third argument to query the same
format constraints used at creation. An empty list means no renderable output
pairs; query errors clear the result. Query again after display or HDR-setting
changes. The query does not reserve capabilities: creation can still fail.
Unsupported backends return an explicit error rather than claiming HDR support.

`Swapchain::selectSurfaceFormat` applies the shared strict/opt-in fallback policy
without creating a swapchain. `Swapchain::isHdrFormatPair`, `isSdrFormatPair`, and
`validateHdrMetadata` are pure backend-independent helpers. After creation,
`swapchain->supportsHdrMetadata()` reports support for its *actual* output mode;
`setHdrMetadata` submits through the backend. Vulkan-specific discovery and
conversion remain implementation details; only Vulkan mapping/diagnostics adapter
tests need native APIs.

Context diagnostics are also backend-neutral. Set `Context::Description::enableValidation`
and supply `diagnosticCallback` plus `diagnosticUserData` when creating the context.
The callback receives `Context::DiagnosticSeverity`, a message ID, and message text.
Check `context->isValidationEnabled()` before claiming validated execution: requesting
validation does not guarantee the layer or diagnostic delivery is available.
Callbacks may run concurrently, must not throw or reenter the render API, and must
copy any strings they retain. Callback state must outlive `Context::free`, including
startup/shutdown diagnostics. Standard backend logging is preserved. A callback
may also receive diagnostics without validation enabled. HDR tests use this interface;
Vulkan owns layer checks, messenger creation, and severity translation internally.
Future backends can deliver their debug-layer diagnostics through the same callback.

Currently the implemented backend is Vulkan. HDR presentation requires Windows HDR enabled, a capable monitor and driver, and
an advertised Vulkan surface format/color-space pair. `VK_EXT_swapchain_colorspace`
is enabled when available; `VK_EXT_hdr_metadata` is optional and independent of
presentation support. Texture-format support alone does not establish that a
monitor supports HDR. This is Vulkan output support, not automatic tone mapping,
OS HDR switching, or Direct3D12 HDR support.

A zero-initialized description with `ColorSpace_Unknown` retains SDR behavior.
Request HDR explicitly and check creation, then use the *actual* description for
pipeline attachment formats and output encoding:

```cpp
Swapchain::Description desc = {};
desc.renderWidth = width; desc.renderHeight = height;
desc.numFrames = 2; desc.windowHandle = window->getNativeHandle();
desc.presentMode = Swapchain::PresentMode_VSync;
desc.format = ResourceFormat_R10G10B10A2_Unorm;
desc.colorSpace = ColorSpace_Hdr10;
desc.allowSdrFallback = false; // strict by default
Swapchain* swapchain = device->createSwapchain(desc);
if (!swapchain) { /* requested pair unavailable or creation failed */ }
else {
    auto actual = swapchain->getDescription();
    // Select shader encoding and pipeline color attachment format from actual.
}
```

HDR10 requires a packed `R10G10B10A2_Unorm` or `B10G10R10A2_Unorm`
attachment and BT.2020 primaries encoded with ST.2084/PQ. scRGB uses
`ResourceFormat_R16G16B16A16_Float`, linear extended sRGB/Rec.709 primaries,
and the Windows convention that 1.0 corresponds to 80 nits. SDR uses the
sRGB nonlinear presentation color space: sRGB attachments encode linear shader
output in hardware, whereas UNORM attachments need shader-side sRGB encoding.
An unsupported explicit HDR pair fails by default. Set `allowSdrFallback` to
opt into a warning and a negotiated SDR pair; no automatic HDR10/scRGB
substitution occurs. Inspect `getDescription()` after creation and rebuild,
including after fallback or a monitor change.
Rebuild also handles same-size format/color-space changes and recreates image
views; obtain new backbuffer views and compatible pipelines afterward. It waits
for the device and releases the old swapchain before recreation. If recreation
fails, the swapchain is invalid; retry rebuild or free it rather than rendering
with its previous images. Keep the desired HDR description for explicit rebuilds;
internal out-of-date rebuilds retain the original HDR request even after fallback.

For HDR10, `Swapchain::HdrMetadata` specifies CIE xy chromaticities for red,
green, blue and white, mastering minimum and maximum luminance, MaxCLL and
MaxFALL; luminance values are in nits (cd/m^2). `setHdrMetadata` returns a
failure for invalid metadata, an unsupported extension, or a non-HDR10
swapchain. Metadata is optional and does not replace correct pixel encoding;
check its result. Accepted metadata is reapplied on HDR10 recreation.

`Test\Vulkan\HdrOutput.frag` demonstrates output from **absolute luminance**
linear Rec.709 RGB (in nits): it converts to BT.2020 and PQ for HDR10, or divides
by 80 for scRGB. The application must perform any exposure and tone mapping
before this step, including choosing an appropriate display peak. To regenerate
the checked-in shader arrays with the Vulkan SDK, run from the repository root:

```powershell
& "$env:VULKAN_SDK\Bin\glslangValidator.exe" -V --target-env vulkan1.2 -x Test\Vulkan\HdrOutput.vert -o Test\Vulkan\HdrOutputVert.inc
& "$env:VULKAN_SDK\Bin\glslangValidator.exe" -V --target-env vulkan1.2 -x Test\Vulkan\HdrOutput.frag -o Test\Vulkan\HdrOutputFrag.inc
```

With `ENABLE_TESTS=ON`, build `RecluseRenderApiTest` and run, for example:

```powershell
cmake --build Local --config Debug --target RecluseRenderApiTest
& .\Local\Test\Debug\RecluseRenderApiTest.exe --gtest_filter="Hdr*.*:VulkanHdr*.*:VulkanPipelineTest.CreatesViewsForEverySwapchainImage"
```

The tests exercise deterministic policy and metadata validation, offscreen GPU
readback against a CPU encoding reference, and advertised HDR presentation.
A display-dependent skip is not evidence that HDR presentation was validated.
