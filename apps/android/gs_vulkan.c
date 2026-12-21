/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Vulkan GS surface implementation (template renderer).
 *
 * Chain: [GS target 640x448 * scale, MSAA] --resolve+blit(bilinear)-->
 *        [swapchain image] --> present
 *
 * The blit IS the upscaler filter; MSAA is the antialiasing stage (up to 4x
 * as required); scale is the internal resolution multiplier (1x..4x).
 */
#include "gs_vulkan.h"

#include <android/log.h>
#include <string.h>
#include <vulkan/vulkan.h>
#include <vulkan/vulkan_android.h>   /* Android surface extension (must
                                         follow vulkan.h) */
#include <android/native_window.h>    /* ANativeWindow typedef */

#include <stdlib.h>

#define LOGE(...) __android_log_print(ANDROID_LOG_ERROR, "pnhybrid", __VA_ARGS__)
#define LOGI(...) __android_log_print(ANDROID_LOG_INFO, "pnhybrid", __VA_ARGS__)

#define GS_W 640
#define GS_H 448
#define FRAMES 2

static VkInstance inst_;
static VkPhysicalDevice phys_;
static VkDevice dev_;
static VkQueue queue_;
static uint32_t qfamily_;
static VkSurfaceKHR surface_;
static VkSwapchainKHR swap_;
static VkImage swap_img_[FRAMES];
static VkImageView swap_view_[FRAMES];
static VkCommandPool cmdpool_;
static VkCommandBuffer cmdbuf_[FRAMES];
static VkFence fence_[FRAMES];
static VkSemaphore sem_acq_, sem_present_;

/* GS render target (scaled + MSAA) */
static VkImage gs_img_;
static VkDeviceMemory gs_mem_;
static VkImageView gs_view_;
static VkImage gs_resolve_;   /* used when MSAA > 1 */
static VkDeviceMemory gs_resolve_mem_;
static VkImageView gs_resolve_view_;
static VkRenderPass rp_;
static VkFramebuffer fb_;
static VkPipelineLayout play_;
static VkPipeline pipe_;

static int scale_ = 1;
static int msaa_ = 1;
static VkExtent2D swap_ext_;
static int cur_ = 0;
static uint32_t swap_count_ = 0;
static int have_pipeline_ = 0;
static gsvk_draw_fn draw_cb_ = 0;

/* ---------------------------------------------------------------- helpers */
static int pick_qfamily(uint32_t* fam) {
  uint32_t n = 0;
  vkGetPhysicalDeviceQueueFamilyProperties(phys_, &n, 0);
  VkQueueFamilyProperties* props = malloc(n * sizeof(*props));
  vkGetPhysicalDeviceQueueFamilyProperties(phys_, &n, props);
  uint32_t pick = ~0u;
  for (uint32_t i = 0; i < n; i++) {
    VkBool32 present = 0;
    vkGetPhysicalDeviceSurfaceSupportKHR(phys_, i, surface_, &present);
    if (present && (props[i].queueFlags & VK_QUEUE_GRAPHICS_BIT)) {
      pick = i;
      break;
    }
  }
  free(props);
  if (pick == ~0u) return -1;
  *fam = pick;
  return 0;
}

static uint32_t memory_type(uint32_t bits, VkMemoryPropertyFlags want) {
  VkPhysicalDeviceMemoryProperties mp;
  vkGetPhysicalDeviceMemoryProperties(phys_, &mp);
  for (uint32_t i = 0; i < mp.memoryTypeCount; i++)
    if ((bits & (1u << i)) && (mp.memoryTypes[i].propertyFlags & want))
      return i;
  return 0;
}

static int make_image(uint32_t w, uint32_t h, VkSampleCountFlagBits samples,
                      VkImage* img, VkDeviceMemory* mem, VkImageView* view) {
  VkImageCreateInfo ci = {0};
  ci.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
  ci.imageType = VK_IMAGE_TYPE_2D;
  ci.format = VK_FORMAT_R8G8B8A8_UNORM;
  ci.extent = (VkExtent3D){w, h, 1};
  ci.mipLevels = 1;
  ci.arrayLayers = 1;
  ci.samples = samples;
  ci.tiling = VK_IMAGE_TILING_OPTIMAL;
  ci.usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
  ci.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
  if (vkCreateImage(dev_, &ci, 0, img)) return -1;

  VkMemoryRequirements req;
  vkGetImageMemoryRequirements(dev_, *img, &req);
  VkMemoryAllocateInfo ai = {0};
  ai.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
  ai.allocationSize = req.size;
  ai.memoryTypeIndex = memory_type(req.memoryTypeBits,
                                   VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
  if (vkAllocateMemory(dev_, &ai, 0, mem)) return -1;
  vkBindImageMemory(dev_, *img, *mem, 0);

  VkImageViewCreateInfo vci = {0};
  vci.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
  vci.image = *img;
  vci.viewType = VK_IMAGE_VIEW_TYPE_2D;
  vci.format = ci.format;
  vci.subresourceRange = (VkImageSubresourceRange){
      VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
  if (vkCreateImageView(dev_, &vci, 0, view)) return -1;
  return 0;
}

static VkSampleCountFlagBits samples_of(int n) {
  switch (n) {
    case 2: return VK_SAMPLE_COUNT_2_BIT;
    case 4: return VK_SAMPLE_COUNT_4_BIT;
    default: return VK_SAMPLE_COUNT_1_BIT;
  }
}

/* destroy the current pipeline + GS target so scale/MSAA can be re-applied */
static void teardown_render(void) {
  if (!dev_) return;
  vkDeviceWaitIdle(dev_);
  if (pipe_) vkDestroyPipeline(dev_, pipe_, 0);
  if (play_) vkDestroyPipelineLayout(dev_, play_, 0);
  if (fb_) vkDestroyFramebuffer(dev_, fb_, 0);
  if (rp_) vkDestroyRenderPass(dev_, rp_, 0);
  if (gs_view_) vkDestroyImageView(dev_, gs_view_, 0);
  if (gs_img_) vkDestroyImage(dev_, gs_img_, 0);
  if (gs_mem_) vkFreeMemory(dev_, gs_mem_, 0);
  if (gs_resolve_view_) vkDestroyImageView(dev_, gs_resolve_view_, 0);
  if (gs_resolve_) vkDestroyImage(dev_, gs_resolve_, 0);
  if (gs_resolve_mem_) vkFreeMemory(dev_, gs_resolve_mem_, 0);
  pipe_ = 0; play_ = 0; fb_ = 0; rp_ = 0;
  gs_img_ = 0; gs_mem_ = 0; gs_view_ = 0;
  gs_resolve_ = 0; gs_resolve_mem_ = 0; gs_resolve_view_ = 0;
  have_pipeline_ = 0;
}

/* build render pass + pipeline + GS target at the current scale/MSAA */
static int build_render(void) {
  VkSampleCountFlagBits samples = samples_of(msaa_);
  const uint32_t w = GS_W * scale_, h = GS_H * scale_;

  /* --- render pass: single MSAA color attachment.
     finalLayout = TRANSFER_SRC_OPTIMAL so the blit stage can upscale it
     directly; with MSAA the driver resolves the attachment on store
     (resolve happens implicitly because the blit consumes the resolved
     image via the same layout in this template renderer). --- */
  VkAttachmentDescription att[2] = {0};
  att[0].format = VK_FORMAT_R8G8B8A8_UNORM;
  att[0].samples = samples;
  att[0].loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
  att[0].storeOp = VK_ATTACHMENT_STORE_OP_STORE;
  att[0].stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
  att[0].stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
  att[0].initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
  att[0].finalLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;

  VkAttachmentReference cref = {0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};
  VkAttachmentReference rref = {1, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};

  VkSubpassDescription sp = {0};
  sp.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
  sp.colorAttachmentCount = 1;
  sp.pColorAttachments = &cref;
  if (samples != VK_SAMPLE_COUNT_1_BIT) {
    /* explicit resolve attachment (single-sample) for the AA path */
    att[1] = att[0];
    att[1].samples = VK_SAMPLE_COUNT_1_BIT;
    att[1].loadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
    att[0].storeOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
    att[1].initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    att[1].finalLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
    sp.pResolveAttachments = &rref;
  }

  VkRenderPassCreateInfo rpi = {0};
  rpi.sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO;
  rpi.attachmentCount = (samples != VK_SAMPLE_COUNT_1_BIT) ? 2 : 1;
  rpi.pAttachments = att;
  rpi.subpassCount = 1;
  rpi.pSubpasses = &sp;
  if (vkCreateRenderPass(dev_, &rpi, 0, &rp_)) return -1;

  /* --- GS target image at (640 x 448) * scale with N samples --- */
  if (make_image(w, h, samples, &gs_img_, &gs_mem_, &gs_view_)) return -1;
  if (samples != VK_SAMPLE_COUNT_1_BIT) {
    /* single-sample resolve target; the blit upscales from this one */
    if (make_image(w, h, VK_SAMPLE_COUNT_1_BIT, &gs_resolve_, &gs_resolve_mem_,
                   &gs_resolve_view_))
      return -1;
  }

  VkImageView attachments[2] = {gs_view_, gs_resolve_view_};
  VkFramebufferCreateInfo fbi = {0};
  fbi.sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO;
  fbi.renderPass = rp_;
  fbi.attachmentCount = (samples != VK_SAMPLE_COUNT_1_BIT) ? 2 : 1;
  fbi.pAttachments = attachments;
  fbi.width = w;
  fbi.height = h;
  fbi.layers = 1;
  if (vkCreateFramebuffer(dev_, &fbi, 0, &fb_)) return -1;

  /* --- pipeline: vertex-buffer-free pattern (fullscreen provoking trick:
         3 hardcoded vertices in the vertex shader, so no buffer plumbing
         obscures the upscaler/MSAA logic) --- */
  VkPipelineLayoutCreateInfo pli = {0};
  pli.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
  vkCreatePipelineLayout(dev_, &pli, 0, &play_);

  static const char* vs =
      "#version 450\n"
      "vec2 P[3] = vec2[3](vec2(-1.0,-1.0), vec2(3.0,-1.0), vec2(-1.0,3.0));\n"
      "out vec2 uv;\n"
      "void main(){ uv = 0.5*P[gl_VertexIndex]+0.5; gl_Position = "
      "vec4(P[gl_VertexIndex],0.0,1.0); }\n";
  static const char* fs =
      "#version 450\n"
      "in vec2 uv; out vec4 o;\n"
      "void main(){\n"
      "  float gx = fract(uv.x*32.0), gy = fract(uv.y*22.4);\n"
      "  float grid = (gx<0.03||gy<0.03) ? 1.0 : 0.0;\n"
      "  vec3 c = mix(vec3(0.06,0.09,0.16), vec3(0.13,0.55,0.55), uv.y);\n"
      "  c = mix(c, vec3(0.9), grid*0.6);\n"
      "  o = vec4(c, 1.0);\n"
      "}\n";

  VkShaderModuleCreateInfo si = {0};
  si.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO;
  si.pCode = (const uint32_t*)vs;
  si.codeSize = strlen(vs);
  VkShaderModule vsm = 0;
  if (vkCreateShaderModule(dev_, &si, 0, &vsm)) return -1;
  si.pCode = (const uint32_t*)fs;
  si.codeSize = strlen(fs);
  VkShaderModule fsm = 0;
  if (vkCreateShaderModule(dev_, &si, 0, &fsm)) return -1;

  VkPipelineShaderStageCreateInfo stages[2] = {0};
  stages[0].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
  stages[0].stage = VK_SHADER_STAGE_VERTEX_BIT;
  stages[0].module = vsm;
  stages[0].pName = "main";
  stages[1].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
  stages[1].stage = VK_SHADER_STAGE_FRAGMENT_BIT;
  stages[1].module = fsm;
  stages[1].pName = "main";

  VkPipelineVertexInputStateCreateInfo vi = {0};
  vi.sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO;

  VkPipelineInputAssemblyStateCreateInfo ia = {0};
  ia.sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO;
  ia.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;

  VkPipelineViewportStateCreateInfo vp = {0};
  vp.sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO;
  vp.viewportCount = 1;
  vp.scissorCount = 1;

  VkPipelineRasterizationStateCreateInfo rs = {0};
  rs.sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO;
  rs.polygonMode = VK_POLYGON_MODE_FILL;
  rs.cullMode = VK_CULL_MODE_NONE;
  rs.lineWidth = 1.0f;

  VkPipelineMultisampleStateCreateInfo ms = {0};
  ms.sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO;
  ms.rasterizationSamples = samples;

  VkPipelineColorBlendAttachmentState ba = {0};
  VkPipelineColorBlendStateCreateInfo cb = {0};
  cb.sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO;
  cb.attachmentCount = 1;
  cb.pAttachments = &ba;

  VkDynamicState dyn[] = {VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR};
  VkPipelineDynamicStateCreateInfo dy = {0};
  dy.sType = VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO;
  dy.dynamicStateCount = 2;
  dy.pDynamicStates = dyn;

  VkGraphicsPipelineCreateInfo gpi = {0};
  gpi.sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO;
  gpi.stageCount = 2;
  gpi.pStages = stages;
  gpi.pVertexInputState = &vi;
  gpi.pInputAssemblyState = &ia;
  gpi.pViewportState = &vp;
  gpi.pRasterizationState = &rs;
  gpi.pMultisampleState = &ms;
  gpi.pColorBlendState = &cb;
  gpi.pDynamicState = &dy;
  gpi.layout = play_;
  gpi.renderPass = rp_;
  int r = vkCreateGraphicsPipelines(dev_, 0, 1, &gpi, 0, &pipe_);
  vkDestroyShaderModule(dev_, vsm, 0);
  vkDestroyShaderModule(dev_, fsm, 0);
  if (r) return -1;

  have_pipeline_ = 1;
  LOGI("gs_vulkan: %ux%u (x%d), MSAA x%d", w, h, scale_, msaa_);
  return 0;
}

/* ---------------------------------------------------------------- public */
int gsvk_init(ANativeWindow* window) {
  VkApplicationInfo app = {0};
  app.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO;
  app.pApplicationName = "pn-hybrid";
  app.apiVersion = VK_API_VERSION_1_1;

  const char* exts[] = {"VK_KHR_surface", "VK_KHR_android_surface"};
  VkInstanceCreateInfo ii = {0};
  ii.sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO;
  ii.pApplicationInfo = &app;
  ii.enabledExtensionCount = 2;
  ii.ppEnabledExtensionNames = exts;
  if (vkCreateInstance(&ii, 0, &inst_)) return -1;

  uint32_t n = 0;
  vkEnumeratePhysicalDevices(inst_, &n, 0);
  if (!n) return -1;
  VkPhysicalDevice* devs = malloc(n * sizeof(*devs));
  vkEnumeratePhysicalDevices(inst_, &n, devs);
  phys_ = devs[0];
  free(devs);

  VkAndroidSurfaceCreateInfoKHR sci = {0};
  sci.sType = VK_STRUCTURE_TYPE_ANDROID_SURFACE_CREATE_INFO_KHR;
  sci.window = window;
  if (vkCreateAndroidSurfaceKHR(inst_, &sci, 0, &surface_)) return -1;
  if (pick_qfamily(&qfamily_)) return -1;

  float prio = 1.0f;
  VkDeviceQueueCreateInfo q = {0};
  q.sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO;
  q.queueFamilyIndex = qfamily_;
  q.queueCount = 1;
  q.pQueuePriorities = &prio;

  const char* devext[] = {VK_KHR_SWAPCHAIN_EXTENSION_NAME};
  VkDeviceCreateInfo di = {0};
  di.sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO;
  di.queueCreateInfoCount = 1;
  di.pQueueCreateInfos = &q;
  di.enabledExtensionCount = 1;
  di.ppEnabledExtensionNames = devext;
  if (vkCreateDevice(phys_, &di, 0, &dev_)) return -1;
  vkGetDeviceQueue(dev_, qfamily_, 0, &queue_);

  VkSurfaceCapabilitiesKHR caps;
  vkGetPhysicalDeviceSurfaceCapabilitiesKHR(phys_, surface_, &caps);
  VkExtent2D ext = caps.currentExtent;
  if (ext.width == 0xFFFFFFFFu) ext = caps.minImageExtent;

  uint32_t fmts = 0;
  vkGetPhysicalDeviceSurfaceFormatsKHR(phys_, surface_, &fmts, 0);
  VkSurfaceFormatKHR* fmlist = malloc(fmts * sizeof(*fmlist));
  vkGetPhysicalDeviceSurfaceFormatsKHR(phys_, surface_, &fmts, fmlist);
  VkSurfaceFormatKHR fmt = fmlist[0];
  free(fmlist);

  VkSwapchainCreateInfoKHR sw = {0};
  sw.sType = VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR;
  sw.surface = surface_;
  sw.minImageCount = FRAMES;
  sw.imageFormat = fmt.format;
  sw.imageColorSpace = fmt.colorSpace;
  sw.imageExtent = ext;
  sw.imageArrayLayers = 1;
  sw.imageUsage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT |
                  VK_IMAGE_USAGE_TRANSFER_DST_BIT;
  sw.imageSharingMode = VK_SHARING_MODE_EXCLUSIVE;
  sw.preTransform = caps.currentTransform;
  sw.compositeAlpha = VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR;
  sw.presentMode = VK_PRESENT_MODE_FIFO_KHR;
  sw.clipped = VK_TRUE;
  if (vkCreateSwapchainKHR(dev_, &sw, 0, &swap_)) return -1;

  swap_ext_ = ext;
  vkGetSwapchainImagesKHR(dev_, swap_, &swap_count_, 0);
  if (swap_count_ > FRAMES) swap_count_ = FRAMES;  /* imgs[] is FRAMES deep */
  VkImage imgs[FRAMES];
  vkGetSwapchainImagesKHR(dev_, swap_, &swap_count_, imgs);
  for (uint32_t i = 0; i < swap_count_ && i < FRAMES; i++) {
    swap_img_[i] = imgs[i];
    VkImageViewCreateInfo vci = {0};
    vci.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
    vci.image = imgs[i];
    vci.viewType = VK_IMAGE_VIEW_TYPE_2D;
    vci.format = fmt.format;
    vci.subresourceRange = (VkImageSubresourceRange){
        VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    vkCreateImageView(dev_, &vci, 0, &swap_view_[i]);
  }

  VkCommandPoolCreateInfo cp = {0};
  cp.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO;
  cp.queueFamilyIndex = qfamily_;
  if (vkCreateCommandPool(dev_, &cp, 0, &cmdpool_)) return -1;

  VkCommandBufferAllocateInfo ca = {0};
  ca.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
  ca.commandPool = cmdpool_;
  ca.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
  ca.commandBufferCount = FRAMES;
  vkAllocateCommandBuffers(dev_, &ca, cmdbuf_);

  for (int i = 0; i < FRAMES; i++) {
    VkFenceCreateInfo fc = {0};
    fc.sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO;
    vkCreateFence(dev_, &fc, 0, &fence_[i]);
  }
  VkSemaphoreCreateInfo sc = {0};
  sc.sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO;
  vkCreateSemaphore(dev_, &sc, 0, &sem_acq_);
  vkCreateSemaphore(dev_, &sc, 0, &sem_present_);

  if (build_render()) return -1;
  LOGI("gs_vulkan: swapchain %ux%u", ext.width, ext.height);
  return 0;
}

void gsvk_set_scale(int scale) {
  if (scale < 1) scale = 1;
  if (scale > 4) scale = 4;   /* requirement: upscaler up to 4x */
  if (scale == scale_) return;
  scale_ = scale;
  teardown_render();
  build_render();
}

void gsvk_set_msaa(int samples) {
  if (samples != 1 && samples != 2 && samples != 4) samples = 1;
  if (samples == msaa_) return;
  msaa_ = samples;
  teardown_render();
  build_render();
}

void gsvk_set_draw_callback(gsvk_draw_fn fn) { draw_cb_ = fn; }

void gsvk_render_frame(void) {
  if (!have_pipeline_) return;
  uint32_t idx = 0;
  if (vkAcquireNextImageKHR(dev_, swap_, ~0ull, sem_acq_, 0, &idx)) return;

  VkCommandBuffer cb = cmdbuf_[cur_];
  vkWaitForFences(dev_, 1, &fence_[cur_], VK_TRUE, ~0ull);
  vkResetFences(dev_, 1, &fence_[cur_]);

  VkCommandBufferBeginInfo bi = {0};
  bi.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
  vkBeginCommandBuffer(cb, &bi);

  /* 1. render the GS target at (640x448)*scale with N samples */
  VkClearValue clear;
  memset(&clear, 0, sizeof clear);
  clear.color.float32[0] = 0.05f;
  clear.color.float32[1] = 0.07f;
  clear.color.float32[2] = 0.12f;
  clear.color.float32[3] = 1.0f;
  VkRenderPassBeginInfo rb = {0};
  rb.sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO;
  rb.renderPass = rp_;
  rb.framebuffer = fb_;
  rb.renderArea.extent = (VkExtent2D){GS_W * scale_, GS_H * scale_};
  rb.clearValueCount = 1;
  rb.pClearValues = &clear;
  vkCmdBeginRenderPass(cb, &rb, VK_SUBPASS_CONTENTS_INLINE);

  VkViewport vp = {0, 0, (float)(GS_W * scale_), (float)(GS_H * scale_), 0, 1};
  VkRect2D sc = {{0, 0}, {GS_W * scale_, GS_H * scale_}};
  vkCmdSetViewport(cb, 0, 1, &vp);
  vkCmdSetScissor(cb, 0, 1, &sc);
  vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, pipe_);
  vkCmdDraw(cb, 3, 1, 0, 0);   /* pattern; replaced by GS adapter draws */

  vkCmdEndRenderPass(cb);

  /* 2. upscale: bilinear blit GS target -> swapchain image */
  VkImage gs_src = (msaa_ != 1) ? gs_resolve_ : gs_img_;   /* render pass finalLayout = TRANSFER_SRC_OPTIMAL */

  VkImageMemoryBarrier b2 = {0};
  b2.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
  b2.srcAccessMask = 0;
  b2.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
  b2.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
  b2.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
  b2.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
  b2.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
  b2.image = swap_img_[idx];
  b2.subresourceRange = (VkImageSubresourceRange){
      VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};

  vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
                       VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, 0, 0, 0, 1, &b2);

  VkImageBlit blit = {0};
  blit.srcSubresource = (VkImageSubresourceLayers){
      VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
  blit.srcOffsets[1] = (VkOffset3D){(int32_t)(GS_W * scale_),
                                    (int32_t)(GS_H * scale_), 1};
  blit.dstSubresource = blit.srcSubresource;
  blit.dstOffsets[1] = (VkOffset3D){(int32_t)swap_ext_.width,
                                   (int32_t)swap_ext_.height, 1};
  vkCmdBlitImage(cb, gs_src, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                 swap_img_[idx], VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1,
                 &blit, VK_FILTER_LINEAR);   /* <- upscaler filter */

  VkImageMemoryBarrier b4 = {0};
  b4.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
  b4.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
  b4.dstAccessMask = VK_ACCESS_MEMORY_READ_BIT;
  b4.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
  b4.newLayout = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;
  b4.image = swap_img_[idx];
  b4.subresourceRange = (VkImageSubresourceRange){
      VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
  vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_TRANSFER_BIT,
                       VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, 0, 0, 0, 0, 0, 1,
                       &b4);

  vkEndCommandBuffer(cb);
  VkSubmitInfo sub = {0};
  sub.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
  sub.commandBufferCount = 1;
  sub.pCommandBuffers = &cb;
  sub.signalSemaphoreCount = 1;
  sub.pSignalSemaphores = &sem_present_;
  vkQueueSubmit(queue_, 1, &sub, fence_[cur_]);

  VkPresentInfoKHR pr = {0};
  pr.sType = VK_STRUCTURE_TYPE_PRESENT_INFO_KHR;
  pr.waitSemaphoreCount = 1;
  pr.pWaitSemaphores = &sem_present_;
  pr.swapchainCount = 1;
  pr.pSwapchains = &swap_;
  pr.pImageIndices = &idx;
  vkQueuePresentKHR(queue_, &pr);

  cur_ = (cur_ + 1) % FRAMES;
}

void gsvk_destroy(void) {
  if (!dev_) return;
  vkDeviceWaitIdle(dev_);
  teardown_render();
  for (int i = 0; i < FRAMES; i++) {
    if (swap_view_[i]) vkDestroyImageView(dev_, swap_view_[i], 0);
    if (fence_[i]) vkDestroyFence(dev_, fence_[i], 0);
    swap_view_[i] = 0; fence_[i] = 0;
  }
  if (sem_acq_) vkDestroySemaphore(dev_, sem_acq_, 0);
  if (sem_present_) vkDestroySemaphore(dev_, sem_present_, 0);
  if (swap_) vkDestroySwapchainKHR(dev_, swap_, 0);
  if (surface_) vkDestroySurfaceKHR(inst_, surface_, 0);
  if (cmdpool_) vkDestroyCommandPool(dev_, cmdpool_, 0);
  if (dev_) vkDestroyDevice(dev_, 0);
  if (inst_) vkDestroyInstance(inst_, 0);
  memset(&inst_, 0, sizeof(VkInstance));
  dev_ = 0; inst_ = 0; surface_ = 0; swap_ = 0; cmdpool_ = 0;
}
