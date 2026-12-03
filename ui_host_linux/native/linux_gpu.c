// Single-TU Linux Vulkan 1.3 renderer + eventfd waker (`thread: Any` per FFI-7).
// Admitted by FFI-3:
// - Every internal helper is `static`; only `hling_*` functions are STB_GLOBAL.
// - Links ONLY the 6 bootstrap entries in `vulkan.symbols` (`libvulkan.so.1`) + glibc base list.
// - Resolves all Vulkan 1.3 core + VK_KHR_swapchain + VK_KHR_wayland_surface commands via
//   vkGetInstanceProcAddr / vkGetDeviceProcAddr.
// - Implements:
//   * VK_KHR_swapchain + D32_SFLOAT depth buffer + 2-frame fence/semaphore pacing
//   * Vulkan 1.3 dynamic rendering (vkCmdBeginRendering) + sync2 (vkCmdPipelineBarrier2)
//   * Two pipelines: early-Z opaque pre-pass (depth write, no blend) + premultiplied alpha pass
//   * Persistently mapped host-visible SSBOs for 128 B Instance stream (binding 0)
//     and Windfoil Rgba32Uint OutlineStore (binding 1)

#define _GNU_SOURCE
#include <stdint.h>
#include <stddef.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "hling_abi.h"
#include "post_spv_embedded.h"

HIRSEL_ABI_TEXT

// ============================================================================
// Frozen Vulkan 1.3 C ABI declarations (libvulkan.so.1)
// ============================================================================

typedef int32_t  VkResult;
typedef uint32_t VkBool32;
typedef uint32_t VkFlags;
typedef uint64_t VkFlags64;
typedef uint64_t VkDeviceSize;
typedef void    *VkInstance;
typedef void    *VkPhysicalDevice;
typedef void    *VkDevice;
typedef void    *VkQueue;
typedef void    *VkCommandBuffer;
typedef uint64_t VkSurfaceKHR;
typedef uint64_t VkSwapchainKHR;
typedef uint64_t VkImage;
typedef uint64_t VkImageView;
typedef uint64_t VkBuffer;
typedef uint64_t VkDeviceMemory;
typedef uint64_t VkShaderModule;
typedef uint64_t VkDescriptorSetLayout;
typedef uint64_t VkDescriptorPool;
typedef uint64_t VkDescriptorSet;
typedef uint64_t VkPipelineLayout;
typedef uint64_t VkPipeline;
typedef uint64_t VkPipelineCache;
typedef uint64_t VkCommandPool;
typedef uint64_t VkSemaphore;
typedef uint64_t VkFence;
typedef uint64_t VkSampler;
typedef void   (*PFN_vkVoidFunction)(void);

#define VK_TRUE  1u
#define VK_FALSE 0u
#define VK_SUCCESS 0
#define VK_SUBOPTIMAL_KHR 1000001003
#define VK_ERROR_OUT_OF_DATE_KHR (-1000001004)
#define VK_WHOLE_SIZE (~0ULL)
#define VK_QUEUE_FAMILY_IGNORED (~0U)
#define VK_MAKE_API_VERSION(v, maj, min, pat) ((((uint32_t)(v)) << 29) | (((uint32_t)(maj)) << 22) | (((uint32_t)(min)) << 12) | ((uint32_t)(pat)))

// Structure types
#define VK_STRUCTURE_TYPE_APPLICATION_INFO                         0u
#define VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO                     1u
#define VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO                 2u
#define VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO                       3u
#define VK_STRUCTURE_TYPE_SUBMIT_INFO                              4u
#define VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO                     5u
#define VK_STRUCTURE_TYPE_FENCE_CREATE_INFO                        8u
#define VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO                    9u
#define VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO                       12u
#define VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO                        14u
#define VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO                   15u
#define VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO                16u
#define VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO        18u
#define VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO  19u
#define VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO 20u
#define VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO      22u
#define VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO 23u
#define VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO   24u
#define VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO 25u
#define VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO   26u
#define VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO       27u
#define VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO            28u
#define VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO              30u
#define VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO                      31u
#define VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO        32u
#define VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO              33u
#define VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO             34u
#define VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET                     35u
#define VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO                 39u
#define VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO             40u
#define VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO                42u
#define VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES      53u
#define VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR                1000001000u
#define VK_STRUCTURE_TYPE_PRESENT_INFO_KHR                         1000001001u
#define VK_STRUCTURE_TYPE_WAYLAND_SURFACE_CREATE_INFO_KHR          1000006000u
#define VK_STRUCTURE_TYPE_RENDERING_INFO                           1000044000u
#define VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO                1000044001u
#define VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO           1000044002u
#define VK_STRUCTURE_TYPE_DEPENDENCY_INFO                          1000314003u
#define VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2                   1000314002u

// Formats, layouts, stages, usage flags
#define VK_FORMAT_R8G8B8A8_UNORM 37u
#define VK_FORMAT_B8G8R8A8_UNORM 44u
#define VK_FORMAT_B8G8R8A8_SRGB  50u
#define VK_FORMAT_D32_SFLOAT     126u
#define VK_IMAGE_LAYOUT_UNDEFINED                        0u
#define VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL         2u
#define VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL 3u
#define VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL         5u
#define VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL             6u
#define VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL             7u
#define VK_IMAGE_LAYOUT_PRESENT_SRC_KHR                  1000001002u
#define VK_IMAGE_ASPECT_COLOR_BIT 0x00000001u
#define VK_IMAGE_ASPECT_DEPTH_BIT 0x00000002u
#define VK_IMAGE_TYPE_2D 1u
#define VK_IMAGE_VIEW_TYPE_2D 1u
#define VK_IMAGE_TILING_OPTIMAL 0u
#define VK_IMAGE_USAGE_TRANSFER_SRC_BIT             0x00000001u
#define VK_IMAGE_USAGE_TRANSFER_DST_BIT             0x00000002u
#define VK_IMAGE_USAGE_SAMPLED_BIT                  0x00000004u
#define VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT         0x00000010u
#define VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT 0x00000020u
#define VK_BUFFER_USAGE_TRANSFER_DST_BIT            0x00000002u
#define VK_BUFFER_USAGE_STORAGE_BUFFER_BIT          0x00000020u
#define VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT         0x00000001u
#define VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT         0x00000002u
#define VK_MEMORY_PROPERTY_HOST_COHERENT_BIT        0x00000004u
#define VK_SHARING_MODE_EXCLUSIVE 0u
#define VK_SAMPLE_COUNT_1_BIT 1u
#define VK_QUEUE_GRAPHICS_BIT 1u
#define VK_SHADER_STAGE_VERTEX_BIT   0x00000001u
#define VK_SHADER_STAGE_FRAGMENT_BIT 0x00000010u
#define VK_DESCRIPTOR_TYPE_SAMPLER        0u
#define VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE  2u
#define VK_DESCRIPTOR_TYPE_STORAGE_BUFFER 7u
#define VK_FILTER_LINEAR                  1u
#define VK_SAMPLER_MIPMAP_MODE_NEAREST    0u
#define VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE 2u
#define VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST  3u
#define VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP 4u
#define VK_POLYGON_MODE_FILL 0u
#define VK_CULL_MODE_NONE 0u
#define VK_FRONT_FACE_CLOCKWISE 1u
#define VK_COMPARE_OP_LESS 1u
#define VK_COMPARE_OP_LESS_OR_EQUAL 3u
#define VK_BLEND_FACTOR_ONE 1u
#define VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA 7u
#define VK_BLEND_OP_ADD 0u
#define VK_DYNAMIC_STATE_VIEWPORT 0u
#define VK_DYNAMIC_STATE_SCISSOR  1u
#define VK_PIPELINE_BIND_POINT_GRAPHICS 0u
#define VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT 0x00000002u
#define VK_COMMAND_BUFFER_LEVEL_PRIMARY 0u
#define VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT 0x00000001u
#define VK_FENCE_CREATE_SIGNALED_BIT 0x00000001u
#define VK_ATTACHMENT_LOAD_OP_LOAD  0u
#define VK_ATTACHMENT_LOAD_OP_CLEAR 1u
#define VK_ATTACHMENT_STORE_OP_STORE 0u
#define VK_ATTACHMENT_STORE_OP_DONT_CARE 1u
#define VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR 0x00000001u
#define VK_PRESENT_MODE_FIFO_KHR 2u
#define VK_PRESENT_MODE_MAILBOX_KHR 1u
#define VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT 0x00000400u
#define VK_PIPELINE_STAGE_2_TOP_OF_PIPE_BIT               0x00000001ULL
#define VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT           0x00000080ULL
#define VK_PIPELINE_STAGE_2_EARLY_FRAGMENT_TESTS_BIT      0x00000100ULL
#define VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT   0x00000400ULL
#define VK_PIPELINE_STAGE_2_TRANSFER_BIT                  0x00001000ULL
#define VK_PIPELINE_STAGE_2_BOTTOM_OF_PIPE_BIT            0x00002000ULL
#define VK_ACCESS_2_COLOR_ATTACHMENT_READ_BIT             0x00000080ULL
#define VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT            0x00000100ULL
#define VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT    0x00000400ULL
#define VK_ACCESS_2_TRANSFER_READ_BIT                     0x00000800ULL
#define VK_ACCESS_2_TRANSFER_WRITE_BIT                    0x00001000ULL
#define VK_ACCESS_2_SHADER_SAMPLED_READ_BIT               0x100000000ULL

#define KIND_BACKDROP_BLUR 11u
#define KIND_LAYER         8u
#define KIND_LAYER_END     9u
#define MAX_LAYER_DEPTH    4u

typedef struct { uint32_t width; uint32_t height; } VkExtent2D;
typedef struct { uint32_t width; uint32_t height; uint32_t depth; } VkExtent3D;
typedef struct { int32_t x; int32_t y; } VkOffset2D;
typedef struct { VkOffset2D offset; VkExtent2D extent; } VkRect2D;
typedef struct { float x; float y; float width; float height; float minDepth; float maxDepth; } VkViewport;

typedef struct {
    uint32_t sType;
    const void *pNext;
    const char *pApplicationName;
    uint32_t applicationVersion;
    const char *pEngineName;
    uint32_t engineVersion;
    uint32_t apiVersion;
} VkApplicationInfo;

typedef struct {
    uint32_t sType;
    const void *pNext;
    VkFlags flags;
    const VkApplicationInfo *pApplicationInfo;
    uint32_t enabledLayerCount;
    const char *const *ppEnabledLayerNames;
    uint32_t enabledExtensionCount;
    const char *const *ppEnabledExtensionNames;
} VkInstanceCreateInfo;

typedef struct {
    uint32_t sType;
    const void *pNext;
    VkFlags flags;
    void *display;
    void *surface;
} VkWaylandSurfaceCreateInfoKHR;

typedef struct {
    VkFlags queueFlags;
    uint32_t queueCount;
    uint32_t timestampValidBits;
    VkExtent3D minImageTransferGranularity;
} VkQueueFamilyProperties;

typedef struct {
    VkFlags propertyFlags;
    uint32_t heapIndex;
} VkMemoryType;

typedef struct {
    VkDeviceSize size;
    VkFlags flags;
} VkMemoryHeap;

typedef struct {
    uint32_t memoryTypeCount;
    VkMemoryType memoryTypes[32];
    uint32_t memoryHeapCount;
    VkMemoryHeap memoryHeaps[16];
} VkPhysicalDeviceMemoryProperties;

typedef struct {
    uint32_t sType;
    void *pNext;
    VkBool32 robustImageAccess;
    VkBool32 inlineUniformBlock;
    VkBool32 descriptorBindingInlineUniformBlockUpdateAfterBind;
    VkBool32 pipelineCreationCacheControl;
    VkBool32 privateData;
    VkBool32 shaderDemoteToHelperInvocation;
    VkBool32 shaderTerminateInvocation;
    VkBool32 subgroupSizeControl;
    VkBool32 computeFullSubgroups;
    VkBool32 synchronization2;
    VkBool32 textureCompressionASTC_HDR;
    VkBool32 shaderZeroInitializeWorkgroupMemory;
    VkBool32 dynamicRendering;
    VkBool32 shaderIntegerDotProduct;
    VkBool32 maintenance4;
} VkPhysicalDeviceVulkan13Features;

typedef struct {
    uint32_t sType;
    const void *pNext;
    VkFlags flags;
    uint32_t queueFamilyIndex;
    uint32_t queueCount;
    const float *pQueuePriorities;
} VkDeviceQueueCreateInfo;

typedef struct {
    uint32_t sType;
    const void *pNext;
    VkFlags flags;
    uint32_t queueCreateInfoCount;
    const VkDeviceQueueCreateInfo *pQueueCreateInfos;
    uint32_t enabledLayerCount;
    const char *const *ppEnabledLayerNames;
    uint32_t enabledExtensionCount;
    const char *const *ppEnabledExtensionNames;
    const void *pEnabledFeatures;
} VkDeviceCreateInfo;

typedef struct {
    uint32_t minImageCount;
    uint32_t maxImageCount;
    VkExtent2D currentExtent;
    VkExtent2D minImageExtent;
    VkExtent2D maxImageExtent;
    uint32_t maxImageArrayLayers;
    VkFlags supportedTransforms;
    uint32_t currentTransform;
    VkFlags supportedCompositeAlpha;
    VkFlags supportedUsageFlags;
} VkSurfaceCapabilitiesKHR;

typedef struct {
    uint32_t format;
    uint32_t colorSpace;
} VkSurfaceFormatKHR;

typedef struct {
    uint32_t sType;
    const void *pNext;
    VkFlags flags;
    VkSurfaceKHR surface;
    uint32_t minImageCount;
    uint32_t imageFormat;
    uint32_t imageColorSpace;
    VkExtent2D imageExtent;
    uint32_t imageArrayLayers;
    VkFlags imageUsage;
    uint32_t imageSharingMode;
    uint32_t queueFamilyIndexCount;
    const uint32_t *pQueueFamilyIndices;
    uint32_t preTransform;
    uint32_t compositeAlpha;
    uint32_t presentMode;
    VkBool32 clipped;
    VkSwapchainKHR oldSwapchain;
} VkSwapchainCreateInfoKHR;

typedef struct {
    uint32_t r, g, b, a;
} VkComponentMapping;

typedef struct {
    VkFlags aspectMask;
    uint32_t baseMipLevel;
    uint32_t levelCount;
    uint32_t baseArrayLayer;
    uint32_t layerCount;
} VkImageSubresourceRange;

typedef struct {
    uint32_t sType;
    const void *pNext;
    VkFlags flags;
    uint32_t imageType;
    uint32_t format;
    VkExtent3D extent;
    uint32_t mipLevels;
    uint32_t arrayLayers;
    uint32_t samples;
    uint32_t tiling;
    VkFlags usage;
    uint32_t sharingMode;
    uint32_t queueFamilyIndexCount;
    const uint32_t *pQueueFamilyIndices;
    uint32_t initialLayout;
} VkImageCreateInfo;

typedef struct {
    uint32_t sType;
    const void *pNext;
    VkFlags flags;
    VkImage image;
    uint32_t viewType;
    uint32_t format;
    VkComponentMapping components;
    VkImageSubresourceRange subresourceRange;
} VkImageViewCreateInfo;

typedef struct {
    VkDeviceSize size;
    VkDeviceSize alignment;
    uint32_t memoryTypeBits;
} VkMemoryRequirements;

typedef struct {
    uint32_t sType;
    const void *pNext;
    VkDeviceSize allocationSize;
    uint32_t memoryTypeIndex;
} VkMemoryAllocateInfo;

typedef struct {
    uint32_t sType;
    const void *pNext;
    VkFlags flags;
    VkDeviceSize size;
    VkFlags usage;
    uint32_t sharingMode;
    uint32_t queueFamilyIndexCount;
    const uint32_t *pQueueFamilyIndices;
} VkBufferCreateInfo;

typedef struct {
    uint32_t sType;
    const void *pNext;
    VkFlags flags;
    size_t codeSize;
    const uint32_t *pCode;
} VkShaderModuleCreateInfo;

typedef struct {
    uint32_t binding;
    uint32_t descriptorType;
    uint32_t descriptorCount;
    VkFlags stageFlags;
    const void *pImmutableSamplers;
} VkDescriptorSetLayoutBinding;

typedef struct {
    uint32_t sType;
    const void *pNext;
    VkFlags flags;
    uint32_t bindingCount;
    const VkDescriptorSetLayoutBinding *pBindings;
} VkDescriptorSetLayoutCreateInfo;

typedef struct {
    uint32_t type;
    uint32_t descriptorCount;
} VkDescriptorPoolSize;

typedef struct {
    uint32_t sType;
    const void *pNext;
    VkFlags flags;
    uint32_t maxSets;
    uint32_t poolSizeCount;
    const VkDescriptorPoolSize *pPoolSizes;
} VkDescriptorPoolCreateInfo;

typedef struct {
    uint32_t sType;
    const void *pNext;
    VkDescriptorPool descriptorPool;
    uint32_t descriptorSetCount;
    const VkDescriptorSetLayout *pSetLayouts;
} VkDescriptorSetAllocateInfo;

typedef struct {
    VkBuffer buffer;
    VkDeviceSize offset;
    VkDeviceSize range;
} VkDescriptorBufferInfo;

typedef struct {
    uint32_t sType;
    const void *pNext;
    VkDescriptorSet dstSet;
    uint32_t dstBinding;
    uint32_t dstArrayElement;
    uint32_t descriptorCount;
    uint32_t descriptorType;
    const void *pImageInfo;
    const VkDescriptorBufferInfo *pBufferInfo;
    const void *pTexelBufferView;
} VkWriteDescriptorSet;

typedef struct {
    VkFlags stageFlags;
    uint32_t offset;
    uint32_t size;
} VkPushConstantRange;

typedef struct {
    uint32_t sType;
    const void *pNext;
    VkFlags flags;
    uint32_t setLayoutCount;
    const VkDescriptorSetLayout *pSetLayouts;
    uint32_t pushConstantRangeCount;
    const VkPushConstantRange *pPushConstantRanges;
} VkPipelineLayoutCreateInfo;

typedef struct {
    uint32_t sType;
    const void *pNext;
    VkFlags flags;
    uint32_t stage;
    VkShaderModule module;
    const char *pName;
    const void *pSpecializationInfo;
} VkPipelineShaderStageCreateInfo;

typedef struct {
    uint32_t sType;
    const void *pNext;
    VkFlags flags;
    uint32_t vertexBindingDescriptionCount;
    const void *pVertexBindingDescriptions;
    uint32_t vertexAttributeDescriptionCount;
    const void *pVertexAttributeDescriptions;
} VkPipelineVertexInputStateCreateInfo;

typedef struct {
    uint32_t sType;
    const void *pNext;
    VkFlags flags;
    uint32_t topology;
    VkBool32 primitiveRestartEnable;
} VkPipelineInputAssemblyStateCreateInfo;

typedef struct {
    uint32_t sType;
    const void *pNext;
    VkFlags flags;
    uint32_t viewportCount;
    const VkViewport *pViewports;
    uint32_t scissorCount;
    const VkRect2D *pScissors;
} VkPipelineViewportStateCreateInfo;

typedef struct {
    uint32_t sType;
    const void *pNext;
    VkFlags flags;
    VkBool32 depthClampEnable;
    VkBool32 rasterizerDiscardEnable;
    uint32_t polygonMode;
    VkFlags cullMode;
    uint32_t frontFace;
    VkBool32 depthBiasEnable;
    float depthBiasConstantFactor;
    float depthBiasClamp;
    float depthBiasSlopeFactor;
    float lineWidth;
} VkPipelineRasterizationStateCreateInfo;

typedef struct {
    uint32_t sType;
    const void *pNext;
    VkFlags flags;
    uint32_t rasterizationSamples;
    VkBool32 sampleShadingEnable;
    float minSampleShading;
    const uint32_t *pSampleMask;
    VkBool32 alphaToCoverageEnable;
    VkBool32 alphaToOneEnable;
} VkPipelineMultisampleStateCreateInfo;

typedef struct {
    uint32_t failOp, passOp, depthFailOp, compareOp, compareMask, writeMask, reference;
} VkStencilOpState;

typedef struct {
    uint32_t sType;
    const void *pNext;
    VkFlags flags;
    VkBool32 depthTestEnable;
    VkBool32 depthWriteEnable;
    uint32_t depthCompareOp;
    VkBool32 depthBoundsTestEnable;
    VkBool32 stencilTestEnable;
    VkStencilOpState front;
    VkStencilOpState back;
    float minDepthBounds;
    float maxDepthBounds;
} VkPipelineDepthStencilStateCreateInfo;

typedef struct {
    VkBool32 blendEnable;
    uint32_t srcColorBlendFactor;
    uint32_t dstColorBlendFactor;
    uint32_t colorBlendOp;
    uint32_t srcAlphaBlendFactor;
    uint32_t dstAlphaBlendFactor;
    uint32_t alphaBlendOp;
    VkFlags colorWriteMask;
} VkPipelineColorBlendAttachmentState;

typedef struct {
    uint32_t sType;
    const void *pNext;
    VkFlags flags;
    VkBool32 logicOpEnable;
    uint32_t logicOp;
    uint32_t attachmentCount;
    const VkPipelineColorBlendAttachmentState *pAttachments;
    float blendConstants[4];
} VkPipelineColorBlendStateCreateInfo;

typedef struct {
    uint32_t sType;
    const void *pNext;
    VkFlags flags;
    uint32_t dynamicStateCount;
    const uint32_t *pDynamicStates;
} VkPipelineDynamicStateCreateInfo;

typedef struct {
    uint32_t sType;
    const void *pNext;
    uint32_t viewMask;
    uint32_t colorAttachmentCount;
    const uint32_t *pColorAttachmentFormats;
    uint32_t depthAttachmentFormat;
    uint32_t stencilAttachmentFormat;
} VkPipelineRenderingCreateInfo;

typedef struct {
    uint32_t sType;
    const void *pNext;
    VkFlags flags;
    uint32_t stageCount;
    const VkPipelineShaderStageCreateInfo *pStages;
    const VkPipelineVertexInputStateCreateInfo *pVertexInputState;
    const VkPipelineInputAssemblyStateCreateInfo *pInputAssemblyState;
    const void *pTessellationState;
    const VkPipelineViewportStateCreateInfo *pViewportState;
    const VkPipelineRasterizationStateCreateInfo *pRasterizationState;
    const VkPipelineMultisampleStateCreateInfo *pMultisampleState;
    const VkPipelineDepthStencilStateCreateInfo *pDepthStencilState;
    const VkPipelineColorBlendStateCreateInfo *pColorBlendState;
    const VkPipelineDynamicStateCreateInfo *pDynamicState;
    VkPipelineLayout layout;
    uint64_t renderPass;
    uint32_t subpass;
    VkPipeline basePipelineHandle;
    int32_t basePipelineIndex;
} VkGraphicsPipelineCreateInfo;

typedef struct {
    uint32_t sType;
    const void *pNext;
    VkFlags flags;
    uint32_t queueFamilyIndex;
} VkCommandPoolCreateInfo;

typedef struct {
    uint32_t sType;
    const void *pNext;
    VkCommandPool commandPool;
    uint32_t level;
    uint32_t commandBufferCount;
} VkCommandBufferAllocateInfo;

typedef struct {
    uint32_t sType;
    const void *pNext;
    VkFlags flags;
    const void *pInheritanceInfo;
} VkCommandBufferBeginInfo;

typedef struct {
    uint32_t sType;
    const void *pNext;
    VkFlags flags;
} VkSemaphoreCreateInfo;

typedef struct {
    uint32_t sType;
    const void *pNext;
    VkFlags flags;
} VkFenceCreateInfo;

typedef union {
    float float32[4];
    int32_t int32[4];
    uint32_t uint32[4];
    struct { float depth; uint32_t stencil; } depthStencil;
} VkClearValue;

typedef struct {
    uint32_t sType;
    const void *pNext;
    VkImageView imageView;
    uint32_t imageLayout;
    uint32_t resolveMode;
    VkImageView resolveImageView;
    uint32_t resolveImageLayout;
    uint32_t loadOp;
    uint32_t storeOp;
    VkClearValue clearValue;
} VkRenderingAttachmentInfo;

typedef struct {
    uint32_t sType;
    const void *pNext;
    VkFlags flags;
    VkRect2D renderArea;
    uint32_t layerCount;
    uint32_t viewMask;
    uint32_t colorAttachmentCount;
    const VkRenderingAttachmentInfo *pColorAttachments;
    const VkRenderingAttachmentInfo *pDepthAttachment;
    const VkRenderingAttachmentInfo *pStencilAttachment;
} VkRenderingInfo;

typedef struct {
    uint32_t sType;
    const void *pNext;
    VkFlags64 srcStageMask;
    VkFlags64 srcAccessMask;
    VkFlags64 dstStageMask;
    VkFlags64 dstAccessMask;
    uint32_t oldLayout;
    uint32_t newLayout;
    uint32_t srcQueueFamilyIndex;
    uint32_t dstQueueFamilyIndex;
    VkImage image;
    VkImageSubresourceRange subresourceRange;
} VkImageMemoryBarrier2;

typedef struct {
    uint32_t sType;
    const void *pNext;
    VkFlags dependencyFlags;
    uint32_t memoryBarrierCount;
    const void *pMemoryBarriers;
    uint32_t bufferMemoryBarrierCount;
    const void *pBufferMemoryBarriers;
    uint32_t imageMemoryBarrierCount;
    const VkImageMemoryBarrier2 *pImageMemoryBarriers;
} VkDependencyInfo;

typedef struct {
    uint32_t sType;
    const void *pNext;
    uint32_t waitSemaphoreCount;
    const VkSemaphore *pWaitSemaphores;
    const VkFlags *pWaitDstStageMask;
    uint32_t commandBufferCount;
    const VkCommandBuffer *pCommandBuffers;
    uint32_t signalSemaphoreCount;
    const VkSemaphore *pSignalSemaphores;
} VkSubmitInfo;

typedef struct {
    uint32_t sType;
    const void *pNext;
    uint32_t waitSemaphoreCount;
    const VkSemaphore *pWaitSemaphores;
    uint32_t swapchainCount;
    const VkSwapchainKHR *pSwapchains;
    const uint32_t *pImageIndices;
    VkResult *pResults;
} VkPresentInfoKHR;

typedef struct {
    float viewport_w;
    float viewport_h;
    float scale_factor;
    float depth_scale;
    uint32_t opaque_pass;
} PushGlobals;

// Imported directly from libvulkan.so.1 (vulkan.symbols)
extern VkResult vkCreateInstance(const VkInstanceCreateInfo *, const void *, VkInstance *);
extern VkResult vkEnumerateInstanceVersion(uint32_t *);
extern PFN_vkVoidFunction vkGetInstanceProcAddr(VkInstance, const char *);
extern PFN_vkVoidFunction vkGetDeviceProcAddr(VkDevice, const char *);

// Instance function pointers
typedef void (*PFN_vkDestroyInstance)(VkInstance, const void *);
typedef VkResult (*PFN_vkEnumeratePhysicalDevices)(VkInstance, uint32_t *, VkPhysicalDevice *);
typedef void (*PFN_vkGetPhysicalDeviceQueueFamilyProperties)(VkPhysicalDevice, uint32_t *, VkQueueFamilyProperties *);
typedef void (*PFN_vkGetPhysicalDeviceMemoryProperties)(VkPhysicalDevice, VkPhysicalDeviceMemoryProperties *);
typedef VkResult (*PFN_vkCreateWaylandSurfaceKHR)(VkInstance, const VkWaylandSurfaceCreateInfoKHR *, const void *, VkSurfaceKHR *);
typedef void (*PFN_vkDestroySurfaceKHR)(VkInstance, VkSurfaceKHR, const void *);
typedef VkResult (*PFN_vkGetPhysicalDeviceSurfaceSupportKHR)(VkPhysicalDevice, uint32_t, VkSurfaceKHR, VkBool32 *);
typedef VkResult (*PFN_vkGetPhysicalDeviceSurfaceCapabilitiesKHR)(VkPhysicalDevice, VkSurfaceKHR, VkSurfaceCapabilitiesKHR *);
typedef VkResult (*PFN_vkGetPhysicalDeviceSurfaceFormatsKHR)(VkPhysicalDevice, VkSurfaceKHR, uint32_t *, VkSurfaceFormatKHR *);
typedef VkResult (*PFN_vkGetPhysicalDeviceSurfacePresentModesKHR)(VkPhysicalDevice, VkSurfaceKHR, uint32_t *, uint32_t *);
typedef VkResult (*PFN_vkCreateDevice)(VkPhysicalDevice, const VkDeviceCreateInfo *, const void *, VkDevice *);

// Device function pointers
typedef void (*PFN_vkDestroyDevice)(VkDevice, const void *);
typedef void (*PFN_vkGetDeviceQueue)(VkDevice, uint32_t, uint32_t, VkQueue *);
typedef VkResult (*PFN_vkDeviceWaitIdle)(VkDevice);
typedef VkResult (*PFN_vkCreateSwapchainKHR)(VkDevice, const VkSwapchainCreateInfoKHR *, const void *, VkSwapchainKHR *);
typedef void (*PFN_vkDestroySwapchainKHR)(VkDevice, VkSwapchainKHR, const void *);
typedef VkResult (*PFN_vkGetSwapchainImagesKHR)(VkDevice, VkSwapchainKHR, uint32_t *, VkImage *);
typedef VkResult (*PFN_vkAcquireNextImageKHR)(VkDevice, VkSwapchainKHR, uint64_t, VkSemaphore, VkFence, uint32_t *);
typedef VkResult (*PFN_vkQueuePresentKHR)(VkQueue, const VkPresentInfoKHR *);
typedef VkResult (*PFN_vkCreateImage)(VkDevice, const VkImageCreateInfo *, const void *, VkImage *);
typedef void (*PFN_vkDestroyImage)(VkDevice, VkImage, const void *);
typedef void (*PFN_vkGetImageMemoryRequirements)(VkDevice, VkImage, VkMemoryRequirements *);
typedef VkResult (*PFN_vkBindImageMemory)(VkDevice, VkImage, VkDeviceMemory, VkDeviceSize);
typedef VkResult (*PFN_vkCreateImageView)(VkDevice, const VkImageViewCreateInfo *, const void *, VkImageView *);
typedef void (*PFN_vkDestroyImageView)(VkDevice, VkImageView, const void *);
typedef VkResult (*PFN_vkCreateBuffer)(VkDevice, const VkBufferCreateInfo *, const void *, VkBuffer *);
typedef void (*PFN_vkDestroyBuffer)(VkDevice, VkBuffer, const void *);
typedef void (*PFN_vkGetBufferMemoryRequirements)(VkDevice, VkBuffer, VkMemoryRequirements *);
typedef VkResult (*PFN_vkBindBufferMemory)(VkDevice, VkBuffer, VkDeviceMemory, VkDeviceSize);
typedef VkResult (*PFN_vkAllocateMemory)(VkDevice, const VkMemoryAllocateInfo *, const void *, VkDeviceMemory *);
typedef void (*PFN_vkFreeMemory)(VkDevice, VkDeviceMemory, const void *);
typedef VkResult (*PFN_vkMapMemory)(VkDevice, VkDeviceMemory, VkDeviceSize, VkDeviceSize, VkFlags, void **);
typedef void (*PFN_vkUnmapMemory)(VkDevice, VkDeviceMemory);
typedef VkResult (*PFN_vkCreateShaderModule)(VkDevice, const VkShaderModuleCreateInfo *, const void *, VkShaderModule *);
typedef void (*PFN_vkDestroyShaderModule)(VkDevice, VkShaderModule, const void *);
typedef VkResult (*PFN_vkCreateDescriptorSetLayout)(VkDevice, const VkDescriptorSetLayoutCreateInfo *, const void *, VkDescriptorSetLayout *);
typedef void (*PFN_vkDestroyDescriptorSetLayout)(VkDevice, VkDescriptorSetLayout, const void *);
typedef VkResult (*PFN_vkCreateDescriptorPool)(VkDevice, const VkDescriptorPoolCreateInfo *, const void *, VkDescriptorPool *);
typedef void (*PFN_vkDestroyDescriptorPool)(VkDevice, VkDescriptorPool, const void *);
typedef VkResult (*PFN_vkAllocateDescriptorSets)(VkDevice, const VkDescriptorSetAllocateInfo *, VkDescriptorSet *);
typedef void (*PFN_vkUpdateDescriptorSets)(VkDevice, uint32_t, const VkWriteDescriptorSet *, uint32_t, const void *);
typedef VkResult (*PFN_vkCreatePipelineLayout)(VkDevice, const VkPipelineLayoutCreateInfo *, const void *, VkPipelineLayout *);
typedef void (*PFN_vkDestroyPipelineLayout)(VkDevice, VkPipelineLayout, const void *);
typedef VkResult (*PFN_vkCreateGraphicsPipelines)(VkDevice, VkPipelineCache, uint32_t, const VkGraphicsPipelineCreateInfo *, const void *, VkPipeline *);
typedef void (*PFN_vkDestroyPipeline)(VkDevice, VkPipeline, const void *);
typedef VkResult (*PFN_vkCreateCommandPool)(VkDevice, const VkCommandPoolCreateInfo *, const void *, VkCommandPool *);
typedef void (*PFN_vkDestroyCommandPool)(VkDevice, VkCommandPool, const void *);
typedef VkResult (*PFN_vkAllocateCommandBuffers)(VkDevice, const VkCommandBufferAllocateInfo *, VkCommandBuffer *);
typedef VkResult (*PFN_vkResetCommandBuffer)(VkCommandBuffer, VkFlags);
typedef VkResult (*PFN_vkBeginCommandBuffer)(VkCommandBuffer, const VkCommandBufferBeginInfo *);
typedef VkResult (*PFN_vkEndCommandBuffer)(VkCommandBuffer);
typedef VkResult (*PFN_vkCreateSemaphore)(VkDevice, const VkSemaphoreCreateInfo *, const void *, VkSemaphore *);
typedef void (*PFN_vkDestroySemaphore)(VkDevice, VkSemaphore, const void *);
typedef VkResult (*PFN_vkCreateFence)(VkDevice, const VkFenceCreateInfo *, const void *, VkFence *);
typedef void (*PFN_vkDestroyFence)(VkDevice, VkFence, const void *);
typedef VkResult (*PFN_vkWaitForFences)(VkDevice, uint32_t, const VkFence *, VkBool32, uint64_t);
typedef VkResult (*PFN_vkResetFences)(VkDevice, uint32_t, const VkFence *);
typedef VkResult (*PFN_vkQueueSubmit)(VkQueue, uint32_t, const VkSubmitInfo *, VkFence);
typedef void (*PFN_vkCmdPipelineBarrier2)(VkCommandBuffer, const VkDependencyInfo *);
typedef void (*PFN_vkCmdBeginRendering)(VkCommandBuffer, const VkRenderingInfo *);
typedef void (*PFN_vkCmdEndRendering)(VkCommandBuffer);
typedef void (*PFN_vkCmdBindPipeline)(VkCommandBuffer, uint32_t, VkPipeline);
typedef void (*PFN_vkCmdBindDescriptorSets)(VkCommandBuffer, uint32_t, VkPipelineLayout, uint32_t, uint32_t, const VkDescriptorSet *, uint32_t, const uint32_t *);
typedef void (*PFN_vkCmdPushConstants)(VkCommandBuffer, VkPipelineLayout, VkFlags, uint32_t, uint32_t, const void *);
typedef void (*PFN_vkCmdSetViewport)(VkCommandBuffer, uint32_t, uint32_t, const VkViewport *);
typedef void (*PFN_vkCmdSetScissor)(VkCommandBuffer, uint32_t, uint32_t, const VkRect2D *);
typedef struct {
    uint32_t aspectMask;
    uint32_t mipLevel;
    uint32_t baseArrayLayer;
    uint32_t layerCount;
} VkImageSubresourceLayers;

typedef struct {
    int32_t x, y, z;
} VkOffset3D;

typedef struct {
    VkDeviceSize bufferOffset;
    uint32_t bufferRowLength;
    uint32_t bufferImageHeight;
    VkImageSubresourceLayers imageSubresource;
    VkOffset3D imageOffset;
    VkExtent3D imageExtent;
} VkBufferImageCopy;

typedef struct {
    VkSampler sampler;
    VkImageView imageView;
    uint32_t imageLayout;
} VkDescriptorImageInfo;

typedef struct {
    uint32_t sType;
    const void *pNext;
    VkFlags flags;
    uint32_t magFilter;
    uint32_t minFilter;
    uint32_t mipmapMode;
    uint32_t addressModeU;
    uint32_t addressModeV;
    uint32_t addressModeW;
    float mipLodBias;
    VkBool32 anisotropyEnable;
    float maxAnisotropy;
    VkBool32 compareEnable;
    uint32_t compareOp;
    float minLod;
    float maxLod;
    uint32_t borderColor;
    VkBool32 unnormalizedCoordinates;
} VkSamplerCreateInfo;

typedef struct {
    VkImageSubresourceLayers srcSubresource;
    VkOffset3D srcOffset;
    VkImageSubresourceLayers dstSubresource;
    VkOffset3D dstOffset;
    VkExtent3D extent;
} VkImageCopy;

typedef struct {
    float rect[4];
    float radii[4];
    float viewport_w;
    float viewport_h;
    float scale_factor;
    float sigma;
    uint32_t mode;
    uint32_t _pad0;
    uint32_t _pad1;
    uint32_t _pad2;
} PostParams;

typedef VkResult (*PFN_vkCreateSampler)(VkDevice, const VkSamplerCreateInfo *, const void *, VkSampler *);
typedef void (*PFN_vkDestroySampler)(VkDevice, VkSampler, const void *);
typedef void (*PFN_vkCmdDraw)(VkCommandBuffer, uint32_t, uint32_t, uint32_t, uint32_t);
typedef void (*PFN_vkCmdCopyImage)(VkCommandBuffer, VkImage, uint32_t, VkImage, uint32_t, uint32_t, const VkImageCopy *);
typedef void (*PFN_vkCmdCopyImageToBuffer)(VkCommandBuffer, VkImage, uint32_t, VkBuffer, uint32_t, const VkBufferImageCopy *);

// ============================================================================
// Renderer state
// ============================================================================

#define MAX_FRAMES_IN_FLIGHT 2u
#define MAX_SWAPCHAIN_IMAGES 8u

typedef struct {
    VkBuffer buffer;
    VkDeviceMemory memory;
    void *mapped;
    VkDeviceSize capacity;
} MappedBuffer;

typedef struct {
    VkImage image;
    VkDeviceMemory memory;
    VkImageView view;
    VkDescriptorSet desc_set;
} OffscreenTarget;

typedef struct {
    VkInstance instance;
    VkPhysicalDevice phys;
    VkDevice device;
    VkQueue queue;
    uint32_t queue_family;
    VkPhysicalDeviceMemoryProperties mem_props;
    VkSurfaceKHR surface;

    VkSwapchainKHR swapchain;
    uint32_t swap_format;
    VkExtent2D swap_extent;
    uint32_t swap_image_count;
    VkImage swap_images[MAX_SWAPCHAIN_IMAGES];
    VkImageView swap_views[MAX_SWAPCHAIN_IMAGES];

    VkImage depth_image;
    VkDeviceMemory depth_mem;
    VkImageView depth_view;

    VkShaderModule vert_mod;
    VkShaderModule frag_mod;
    VkDescriptorSetLayout desc_layout;
    VkDescriptorPool desc_pool;
    VkDescriptorSet desc_set;
    VkPipelineLayout pipe_layout;
    VkPipeline pipe_opaque;
    VkPipeline pipe_alpha;

    // Multi-pass BackdropBlur + KIND_LAYER post-processing resources
    VkShaderModule post_vert_mod;
    VkShaderModule post_frag_mod;
    VkSampler post_sampler;
    VkDescriptorSetLayout post_dsl;
    VkDescriptorPool post_dp;
    VkPipelineLayout post_pl;
    VkPipeline pipe_post_copy;
    VkPipeline pipe_post_blend;
    OffscreenTarget blur_a;
    OffscreenTarget blur_b;
    OffscreenTarget layer_pool[MAX_LAYER_DEPTH];
    uint32_t post_width;
    uint32_t post_height;
    uint32_t post_format;

    VkCommandPool cmd_pool;
    VkCommandBuffer cmd_bufs[MAX_FRAMES_IN_FLIGHT];
    VkSemaphore img_avail[MAX_FRAMES_IN_FLIGHT];
    VkSemaphore render_done[MAX_FRAMES_IN_FLIGHT];
    VkFence in_flight[MAX_FRAMES_IN_FLIGHT];
    uint32_t frame_slot;

    MappedBuffer instance_ssbo;
    MappedBuffer outline_ssbo;
    MappedBuffer image_ssbo;

    // Function tables
    PFN_vkDestroyInstance pfn_destroy_instance;
    PFN_vkDestroySurfaceKHR pfn_destroy_surface;
    PFN_vkGetPhysicalDeviceSurfaceCapabilitiesKHR pfn_surf_caps;
    PFN_vkGetPhysicalDeviceSurfaceFormatsKHR pfn_surf_fmts;
    PFN_vkGetPhysicalDeviceSurfacePresentModesKHR pfn_surf_modes;
    PFN_vkDestroyDevice pfn_destroy_device;
    PFN_vkDeviceWaitIdle pfn_wait_idle;
    PFN_vkCreateSwapchainKHR pfn_create_swapchain;
    PFN_vkDestroySwapchainKHR pfn_destroy_swapchain;
    PFN_vkGetSwapchainImagesKHR pfn_get_swap_images;
    PFN_vkAcquireNextImageKHR pfn_acquire_next;
    PFN_vkQueuePresentKHR pfn_present;
    PFN_vkCreateImage pfn_create_image;
    PFN_vkDestroyImage pfn_destroy_image;
    PFN_vkGetImageMemoryRequirements pfn_img_mem_req;
    PFN_vkBindImageMemory pfn_bind_img_mem;
    PFN_vkCreateImageView pfn_create_view;
    PFN_vkDestroyImageView pfn_destroy_view;
    PFN_vkCreateBuffer pfn_create_buffer;
    PFN_vkDestroyBuffer pfn_destroy_buffer;
    PFN_vkGetBufferMemoryRequirements pfn_buf_mem_req;
    PFN_vkBindBufferMemory pfn_bind_buf_mem;
    PFN_vkAllocateMemory pfn_alloc_mem;
    PFN_vkFreeMemory pfn_free_mem;
    PFN_vkMapMemory pfn_map_mem;
    PFN_vkUnmapMemory pfn_unmap_mem;
    PFN_vkCreateShaderModule pfn_create_shader;
    PFN_vkDestroyShaderModule pfn_destroy_shader;
    PFN_vkCreateDescriptorSetLayout pfn_create_dsl;
    PFN_vkDestroyDescriptorSetLayout pfn_destroy_dsl;
    PFN_vkCreateDescriptorPool pfn_create_dp;
    PFN_vkDestroyDescriptorPool pfn_destroy_dp;
    PFN_vkAllocateDescriptorSets pfn_alloc_ds;
    PFN_vkUpdateDescriptorSets pfn_update_ds;
    PFN_vkCreatePipelineLayout pfn_create_pl;
    PFN_vkDestroyPipelineLayout pfn_destroy_pl;
    PFN_vkCreateGraphicsPipelines pfn_create_pipes;
    PFN_vkDestroyPipeline pfn_destroy_pipe;
    PFN_vkCreateCommandPool pfn_create_cp;
    PFN_vkDestroyCommandPool pfn_destroy_cp;
    PFN_vkAllocateCommandBuffers pfn_alloc_cb;
    PFN_vkResetCommandBuffer pfn_reset_cb;
    PFN_vkBeginCommandBuffer pfn_begin_cb;
    PFN_vkEndCommandBuffer pfn_end_cb;
    PFN_vkCreateSemaphore pfn_create_sem;
    PFN_vkDestroySemaphore pfn_destroy_sem;
    PFN_vkCreateFence pfn_create_fence;
    PFN_vkDestroyFence pfn_destroy_fence;
    PFN_vkWaitForFences pfn_wait_fences;
    PFN_vkResetFences pfn_reset_fences;
    PFN_vkQueueSubmit pfn_queue_submit;
    PFN_vkCmdPipelineBarrier2 pfn_cmd_barrier2;
    PFN_vkCmdBeginRendering pfn_cmd_begin_rendering;
    PFN_vkCmdEndRendering pfn_cmd_end_rendering;
    PFN_vkCmdBindPipeline pfn_cmd_bind_pipe;
    PFN_vkCmdBindDescriptorSets pfn_cmd_bind_ds;
    PFN_vkCmdPushConstants pfn_cmd_push;
    PFN_vkCmdSetViewport pfn_cmd_viewport;
    PFN_vkCmdSetScissor pfn_cmd_scissor;
    PFN_vkCreateSampler pfn_create_sampler;
    PFN_vkDestroySampler pfn_destroy_sampler;
    PFN_vkCmdDraw pfn_cmd_draw;
    PFN_vkCmdCopyImage pfn_cmd_copy_image;
    PFN_vkCmdCopyImageToBuffer pfn_cmd_copy_img_to_buf;

    uint32_t width;
    uint32_t height;
    uint32_t api_version;
    uint64_t outlines_gen;
    uint64_t frames_submitted;
    uint64_t last_instance_count;
} LinuxGpuState;

// ============================================================================
// Internal Vulkan helpers (all `static` for FFI-3 symbol-prefix discipline)
// ============================================================================

static int32_t find_memory_type(const LinuxGpuState *st, uint32_t type_bits, VkFlags props) {
    for (uint32_t i = 0; i < st->mem_props.memoryTypeCount; i++) {
        if ((type_bits & (1u << i)) && ((st->mem_props.memoryTypes[i].propertyFlags & props) == props)) {
            return (int32_t)i;
        }
    }
    return -1;
}

static void destroy_mapped_buffer(LinuxGpuState *st, MappedBuffer *mb) {
    if (!st->device) return;
    if (mb->mapped && st->pfn_unmap_mem) {
        st->pfn_unmap_mem(st->device, mb->memory);
        mb->mapped = NULL;
    }
    if (mb->buffer && st->pfn_destroy_buffer) {
        st->pfn_destroy_buffer(st->device, mb->buffer, NULL);
        mb->buffer = 0;
    }
    if (mb->memory && st->pfn_free_mem) {
        st->pfn_free_mem(st->device, mb->memory, NULL);
        mb->memory = 0;
    }
    mb->capacity = 0;
}

static void update_ssbo_descriptors(LinuxGpuState *st) {
    if (!st->device || !st->desc_set || !st->pfn_update_ds) return;
    VkWriteDescriptorSet writes[3];
    VkDescriptorBufferInfo infos[3];
    uint32_t count = 0;

    if (st->instance_ssbo.buffer) {
        infos[count].buffer = st->instance_ssbo.buffer;
        infos[count].offset = 0;
        infos[count].range = VK_WHOLE_SIZE;
        memset(&writes[count], 0, sizeof(writes[count]));
        writes[count].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
        writes[count].dstSet = st->desc_set;
        writes[count].dstBinding = 0;
        writes[count].descriptorCount = 1;
        writes[count].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
        writes[count].pBufferInfo = &infos[count];
        count++;
    }
    if (st->outline_ssbo.buffer) {
        infos[count].buffer = st->outline_ssbo.buffer;
        infos[count].offset = 0;
        infos[count].range = VK_WHOLE_SIZE;
        memset(&writes[count], 0, sizeof(writes[count]));
        writes[count].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
        writes[count].dstSet = st->desc_set;
        writes[count].dstBinding = 1;
        writes[count].descriptorCount = 1;
        writes[count].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
        writes[count].pBufferInfo = &infos[count];
        count++;
    }
    if (st->image_ssbo.buffer) {
        infos[count].buffer = st->image_ssbo.buffer;
        infos[count].offset = 0;
        infos[count].range = VK_WHOLE_SIZE;
        memset(&writes[count], 0, sizeof(writes[count]));
        writes[count].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
        writes[count].dstSet = st->desc_set;
        writes[count].dstBinding = 2;
        writes[count].descriptorCount = 1;
        writes[count].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
        writes[count].pBufferInfo = &infos[count];
        count++;
    }
    if (count > 0) {
        st->pfn_update_ds(st->device, count, writes, 0, NULL);
    }
}

static int ensure_mapped_buffer(LinuxGpuState *st, MappedBuffer *mb, VkDeviceSize need) {
    if (!st->device || !st->pfn_create_buffer || !st->pfn_alloc_mem) return -1;
    if (need < 65536u) need = 65536u;
    if (mb->buffer && mb->capacity >= need) return 0;

    if (st->pfn_wait_idle) st->pfn_wait_idle(st->device);
    destroy_mapped_buffer(st, mb);

    VkDeviceSize cap = need;
    if (cap < 262144u) cap = 262144u;

    VkBufferCreateInfo bci = {0};
    bci.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
    bci.size = cap;
    bci.usage = VK_BUFFER_USAGE_STORAGE_BUFFER_BIT;
    bci.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    if (st->pfn_create_buffer(st->device, &bci, NULL, &mb->buffer) != VK_SUCCESS) return -2;

    VkMemoryRequirements req = {0};
    st->pfn_buf_mem_req(st->device, mb->buffer, &req);
    int32_t mt = find_memory_type(st, req.memoryTypeBits,
        VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
    if (mt < 0) {
        destroy_mapped_buffer(st, mb);
        return -3;
    }

    VkMemoryAllocateInfo mai = {0};
    mai.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
    mai.allocationSize = req.size;
    mai.memoryTypeIndex = (uint32_t)mt;
    if (st->pfn_alloc_mem(st->device, &mai, NULL, &mb->memory) != VK_SUCCESS) {
        destroy_mapped_buffer(st, mb);
        return -4;
    }
    if (st->pfn_bind_buf_mem(st->device, mb->buffer, mb->memory, 0) != VK_SUCCESS) {
        destroy_mapped_buffer(st, mb);
        return -5;
    }
    if (st->pfn_map_mem(st->device, mb->memory, 0, cap, 0, &mb->mapped) != VK_SUCCESS) {
        destroy_mapped_buffer(st, mb);
        return -6;
    }
    mb->capacity = cap;
    update_ssbo_descriptors(st);
    return 0;
}

static void destroy_swapchain_resources(LinuxGpuState *st) {
    if (!st->device) return;
    if (st->depth_view && st->pfn_destroy_view) {
        st->pfn_destroy_view(st->device, st->depth_view, NULL);
        st->depth_view = 0;
    }
    if (st->depth_image && st->pfn_destroy_image) {
        st->pfn_destroy_image(st->device, st->depth_image, NULL);
        st->depth_image = 0;
    }
    if (st->depth_mem && st->pfn_free_mem) {
        st->pfn_free_mem(st->device, st->depth_mem, NULL);
        st->depth_mem = 0;
    }
    for (uint32_t i = 0; i < st->swap_image_count; i++) {
        if (st->swap_views[i] && st->pfn_destroy_view) {
            st->pfn_destroy_view(st->device, st->swap_views[i], NULL);
            st->swap_views[i] = 0;
        }
    }
    st->swap_image_count = 0;
    if (st->swapchain && st->pfn_destroy_swapchain) {
        st->pfn_destroy_swapchain(st->device, st->swapchain, NULL);
        st->swapchain = 0;
    }
}

static int create_swapchain_resources(LinuxGpuState *st) {
    if (!st->device || !st->surface || !st->pfn_surf_caps || !st->pfn_create_swapchain) return -1;
    destroy_swapchain_resources(st);

    VkSurfaceCapabilitiesKHR caps = {0};
    if (st->pfn_surf_caps(st->phys, st->surface, &caps) != VK_SUCCESS) return -2;

    uint32_t fmt_count = 0;
    st->pfn_surf_fmts(st->phys, st->surface, &fmt_count, NULL);
    VkSurfaceFormatKHR chosen = { VK_FORMAT_B8G8R8A8_UNORM, 0u };
    if (fmt_count > 0) {
        VkSurfaceFormatKHR *fmts = (VkSurfaceFormatKHR *)calloc(fmt_count, sizeof(VkSurfaceFormatKHR));
        if (fmts) {
            if (st->pfn_surf_fmts(st->phys, st->surface, &fmt_count, fmts) == VK_SUCCESS) {
                chosen = fmts[0];
                for (uint32_t i = 0; i < fmt_count; i++) {
                    if (fmts[i].format == VK_FORMAT_B8G8R8A8_UNORM || fmts[i].format == VK_FORMAT_B8G8R8A8_SRGB) {
                        chosen = fmts[i];
                        if (fmts[i].format == VK_FORMAT_B8G8R8A8_UNORM) break;
                    }
                }
            }
            free(fmts);
        }
    }
    st->swap_format = chosen.format;

    uint32_t mode_count = 0;
    uint32_t present_mode = VK_PRESENT_MODE_FIFO_KHR;
    if (st->pfn_surf_modes && st->pfn_surf_modes(st->phys, st->surface, &mode_count, NULL) == VK_SUCCESS && mode_count > 0) {
        uint32_t *modes = (uint32_t *)calloc(mode_count, sizeof(uint32_t));
        if (modes) {
            if (st->pfn_surf_modes(st->phys, st->surface, &mode_count, modes) == VK_SUCCESS) {
                for (uint32_t i = 0; i < mode_count; i++) {
                    if (modes[i] == VK_PRESENT_MODE_MAILBOX_KHR) {
                        present_mode = VK_PRESENT_MODE_MAILBOX_KHR;
                        break;
                    }
                }
            }
            free(modes);
        }
    }

    VkExtent2D ext = { st->width, st->height };
    if (caps.currentExtent.width != 0xFFFFFFFFu && caps.currentExtent.width > 0) {
        ext = caps.currentExtent;
    }
    if (ext.width == 0) ext.width = 1;
    if (ext.height == 0) ext.height = 1;
    st->swap_extent = ext;

    uint32_t img_count = caps.minImageCount + 1u;
    if (caps.maxImageCount > 0 && img_count > caps.maxImageCount) img_count = caps.maxImageCount;
    if (img_count > MAX_SWAPCHAIN_IMAGES) img_count = MAX_SWAPCHAIN_IMAGES;

    VkSwapchainCreateInfoKHR sci = {0};
    sci.sType = VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR;
    sci.surface = st->surface;
    sci.minImageCount = img_count;
    sci.imageFormat = chosen.format;
    sci.imageColorSpace = chosen.colorSpace;
    sci.imageExtent = ext;
    sci.imageArrayLayers = 1;
    sci.imageUsage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
    if (caps.supportedUsageFlags & VK_IMAGE_USAGE_TRANSFER_SRC_BIT) {
        sci.imageUsage |= VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
    }
    sci.imageSharingMode = VK_SHARING_MODE_EXCLUSIVE;
    sci.preTransform = caps.currentTransform;
    sci.compositeAlpha = VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR;
    sci.presentMode = present_mode;
    sci.clipped = VK_TRUE;

    if (st->pfn_create_swapchain(st->device, &sci, NULL, &st->swapchain) != VK_SUCCESS) return -3;

    uint32_t actual = 0;
    st->pfn_get_swap_images(st->device, st->swapchain, &actual, NULL);
    if (actual > MAX_SWAPCHAIN_IMAGES) actual = MAX_SWAPCHAIN_IMAGES;
    st->pfn_get_swap_images(st->device, st->swapchain, &actual, st->swap_images);
    st->swap_image_count = actual;

    for (uint32_t i = 0; i < actual; i++) {
        VkImageViewCreateInfo ivci = {0};
        ivci.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
        ivci.image = st->swap_images[i];
        ivci.viewType = VK_IMAGE_VIEW_TYPE_2D;
        ivci.format = chosen.format;
        ivci.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
        ivci.subresourceRange.levelCount = 1;
        ivci.subresourceRange.layerCount = 1;
        if (st->pfn_create_view(st->device, &ivci, NULL, &st->swap_views[i]) != VK_SUCCESS) return -4;
    }

    // Create matching D32_SFLOAT depth buffer for GPUI early-Z opaque pre-pass.
    VkImageCreateInfo ici = {0};
    ici.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
    ici.imageType = VK_IMAGE_TYPE_2D;
    ici.format = VK_FORMAT_D32_SFLOAT;
    ici.extent.width = ext.width;
    ici.extent.height = ext.height;
    ici.extent.depth = 1;
    ici.mipLevels = 1;
    ici.arrayLayers = 1;
    ici.samples = VK_SAMPLE_COUNT_1_BIT;
    ici.tiling = VK_IMAGE_TILING_OPTIMAL;
    ici.usage = VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT;
    ici.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    ici.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    if (st->pfn_create_image(st->device, &ici, NULL, &st->depth_image) != VK_SUCCESS) return -5;

    VkMemoryRequirements dreq = {0};
    st->pfn_img_mem_req(st->device, st->depth_image, &dreq);
    int32_t dmt = find_memory_type(st, dreq.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    if (dmt < 0) dmt = find_memory_type(st, dreq.memoryTypeBits, 0);
    if (dmt < 0) return -6;

    VkMemoryAllocateInfo dmai = {0};
    dmai.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
    dmai.allocationSize = dreq.size;
    dmai.memoryTypeIndex = (uint32_t)dmt;
    if (st->pfn_alloc_mem(st->device, &dmai, NULL, &st->depth_mem) != VK_SUCCESS) return -7;
    if (st->pfn_bind_img_mem(st->device, st->depth_image, st->depth_mem, 0) != VK_SUCCESS) return -8;

    VkImageViewCreateInfo divci = {0};
    divci.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
    divci.image = st->depth_image;
    divci.viewType = VK_IMAGE_VIEW_TYPE_2D;
    divci.format = VK_FORMAT_D32_SFLOAT;
    divci.subresourceRange.aspectMask = VK_IMAGE_ASPECT_DEPTH_BIT;
    divci.subresourceRange.levelCount = 1;
    divci.subresourceRange.layerCount = 1;
    if (st->pfn_create_view(st->device, &divci, NULL, &st->depth_view) != VK_SUCCESS) return -9;

    return 0;
}

static int create_graphics_pipelines(LinuxGpuState *st) {
    if (!st->device || !st->vert_mod || !st->frag_mod || !st->pipe_layout || !st->pfn_create_pipes) return 0;

    VkPipelineShaderStageCreateInfo stages[2];
    memset(stages, 0, sizeof(stages));
    stages[0].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    stages[0].stage = VK_SHADER_STAGE_VERTEX_BIT;
    stages[0].module = st->vert_mod;
    stages[0].pName = "main";
    stages[1].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    stages[1].stage = VK_SHADER_STAGE_FRAGMENT_BIT;
    stages[1].module = st->frag_mod;
    stages[1].pName = "main";

    VkPipelineVertexInputStateCreateInfo vi = {0};
    vi.sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO;

    VkPipelineInputAssemblyStateCreateInfo ia = {0};
    ia.sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO;
    ia.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP;

    VkPipelineViewportStateCreateInfo vp = {0};
    vp.sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO;
    vp.viewportCount = 1;
    vp.scissorCount = 1;

    VkPipelineRasterizationStateCreateInfo rs = {0};
    rs.sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO;
    rs.polygonMode = VK_POLYGON_MODE_FILL;
    rs.cullMode = VK_CULL_MODE_NONE;
    rs.frontFace = VK_FRONT_FACE_CLOCKWISE;
    rs.lineWidth = 1.0f;

    VkPipelineMultisampleStateCreateInfo ms = {0};
    ms.sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO;
    ms.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;

    uint32_t dyn_states[2] = { VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR };
    VkPipelineDynamicStateCreateInfo dyn = {0};
    dyn.sType = VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO;
    dyn.dynamicStateCount = 2;
    dyn.pDynamicStates = dyn_states;

    uint32_t color_fmt = st->swap_format ? st->swap_format : VK_FORMAT_R8G8B8A8_UNORM;
    VkPipelineRenderingCreateInfo prci = {0};
    prci.sType = VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO;
    prci.colorAttachmentCount = 1;
    prci.pColorAttachmentFormats = &color_fmt;
    prci.depthAttachmentFormat = VK_FORMAT_D32_SFLOAT;

    // 1. Opaque early-Z pre-pass pipeline.
    VkPipelineDepthStencilStateCreateInfo ds_opaque = {0};
    ds_opaque.sType = VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO;
    ds_opaque.depthTestEnable = VK_TRUE;
    ds_opaque.depthWriteEnable = VK_TRUE;
    ds_opaque.depthCompareOp = VK_COMPARE_OP_LESS_OR_EQUAL;

    VkPipelineColorBlendAttachmentState cba_opaque = {0};
    cba_opaque.blendEnable = VK_FALSE;
    cba_opaque.colorWriteMask = 0xFu;
    VkPipelineColorBlendStateCreateInfo cb_opaque = {0};
    cb_opaque.sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO;
    cb_opaque.attachmentCount = 1;
    cb_opaque.pAttachments = &cba_opaque;

    VkGraphicsPipelineCreateInfo gp_opaque = {0};
    gp_opaque.sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO;
    gp_opaque.pNext = &prci;
    gp_opaque.stageCount = 2;
    gp_opaque.pStages = stages;
    gp_opaque.pVertexInputState = &vi;
    gp_opaque.pInputAssemblyState = &ia;
    gp_opaque.pViewportState = &vp;
    gp_opaque.pRasterizationState = &rs;
    gp_opaque.pMultisampleState = &ms;
    gp_opaque.pDepthStencilState = &ds_opaque;
    gp_opaque.pColorBlendState = &cb_opaque;
    gp_opaque.pDynamicState = &dyn;
    gp_opaque.layout = st->pipe_layout;

    // 2. Premultiplied alpha pass pipeline (reads early-Z depth buffer).
    VkPipelineDepthStencilStateCreateInfo ds_alpha = {0};
    ds_alpha.sType = VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO;
    ds_alpha.depthTestEnable = VK_TRUE;
    ds_alpha.depthWriteEnable = VK_FALSE;
    ds_alpha.depthCompareOp = VK_COMPARE_OP_LESS_OR_EQUAL;

    VkPipelineColorBlendAttachmentState cba_alpha = {0};
    cba_alpha.blendEnable = VK_TRUE;
    cba_alpha.srcColorBlendFactor = VK_BLEND_FACTOR_ONE;
    cba_alpha.dstColorBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
    cba_alpha.colorBlendOp = VK_BLEND_OP_ADD;
    cba_alpha.srcAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
    cba_alpha.dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
    cba_alpha.alphaBlendOp = VK_BLEND_OP_ADD;
    cba_alpha.colorWriteMask = 0xFu;
    VkPipelineColorBlendStateCreateInfo cb_alpha = {0};
    cb_alpha.sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO;
    cb_alpha.attachmentCount = 1;
    cb_alpha.pAttachments = &cba_alpha;

    VkGraphicsPipelineCreateInfo gp_alpha = gp_opaque;
    gp_alpha.pDepthStencilState = &ds_alpha;
    gp_alpha.pColorBlendState = &cb_alpha;

    VkGraphicsPipelineCreateInfo infos[2] = { gp_opaque, gp_alpha };
    VkPipeline out_pipes[2] = { 0, 0 };
    if (st->pfn_create_pipes(st->device, 0, 2, infos, NULL, out_pipes) != VK_SUCCESS) return -1;
    st->pipe_opaque = out_pipes[0];
    st->pipe_alpha = out_pipes[1];
    return 0;
}

static void destroy_offscreen_target(LinuxGpuState *st, OffscreenTarget *t) {
    if (!st->device) return;
    if (t->view && st->pfn_destroy_view) { st->pfn_destroy_view(st->device, t->view, NULL); t->view = 0; }
    if (t->image && st->pfn_destroy_image) { st->pfn_destroy_image(st->device, t->image, NULL); t->image = 0; }
    if (t->memory && st->pfn_free_mem) { st->pfn_free_mem(st->device, t->memory, NULL); t->memory = 0; }
    t->desc_set = 0;
}

static void destroy_post_targets(LinuxGpuState *st) {
    destroy_offscreen_target(st, &st->blur_a);
    destroy_offscreen_target(st, &st->blur_b);
    for (uint32_t i = 0; i < MAX_LAYER_DEPTH; i++) {
        destroy_offscreen_target(st, &st->layer_pool[i]);
    }
    if (st->post_dp && st->pfn_destroy_dp) {
        st->pfn_destroy_dp(st->device, st->post_dp, NULL);
        st->post_dp = 0;
    }
    st->post_width = 0;
    st->post_height = 0;
    st->post_format = 0;
}

static int create_offscreen_target(LinuxGpuState *st, OffscreenTarget *t, uint32_t w, uint32_t h, uint32_t fmt) {
    VkImageCreateInfo ici = {0};
    ici.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
    ici.imageType = VK_IMAGE_TYPE_2D;
    ici.format = fmt;
    ici.extent.width = w;
    ici.extent.height = h;
    ici.extent.depth = 1u;
    ici.mipLevels = 1u;
    ici.arrayLayers = 1u;
    ici.samples = VK_SAMPLE_COUNT_1_BIT;
    ici.tiling = VK_IMAGE_TILING_OPTIMAL;
    ici.usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT
              | VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
    ici.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    ici.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    if (st->pfn_create_image(st->device, &ici, NULL, &t->image) != VK_SUCCESS) return -1;

    VkMemoryRequirements req = {0};
    st->pfn_img_mem_req(st->device, t->image, &req);
    int32_t mt = find_memory_type(st, req.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    if (mt < 0) mt = find_memory_type(st, req.memoryTypeBits, 0);
    if (mt < 0) return -2;
    VkMemoryAllocateInfo mai = { VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, NULL, req.size, (uint32_t)mt };
    if (st->pfn_alloc_mem(st->device, &mai, NULL, &t->memory) != VK_SUCCESS) return -3;
    if (st->pfn_bind_img_mem(st->device, t->image, t->memory, 0) != VK_SUCCESS) return -4;

    VkImageViewCreateInfo ivci = {0};
    ivci.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
    ivci.image = t->image;
    ivci.viewType = VK_IMAGE_VIEW_TYPE_2D;
    ivci.format = fmt;
    ivci.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    ivci.subresourceRange.levelCount = 1u;
    ivci.subresourceRange.layerCount = 1u;
    if (st->pfn_create_view(st->device, &ivci, NULL, &t->view) != VK_SUCCESS) return -5;

    VkDescriptorSetAllocateInfo dsai = {0};
    dsai.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
    dsai.descriptorPool = st->post_dp;
    dsai.descriptorSetCount = 1u;
    dsai.pSetLayouts = &st->post_dsl;
    if (st->pfn_alloc_ds(st->device, &dsai, &t->desc_set) != VK_SUCCESS) return -6;

    VkDescriptorImageInfo img_info = { 0, t->view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL };
    VkDescriptorImageInfo samp_info = { st->post_sampler, 0, VK_IMAGE_LAYOUT_UNDEFINED };
    VkWriteDescriptorSet writes[2];
    memset(writes, 0, sizeof(writes));
    writes[0].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
    writes[0].dstSet = t->desc_set;
    writes[0].dstBinding = 0u;
    writes[0].descriptorCount = 1u;
    writes[0].descriptorType = VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE;
    writes[0].pImageInfo = &img_info;
    writes[1].sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
    writes[1].dstSet = t->desc_set;
    writes[1].dstBinding = 1u;
    writes[1].descriptorCount = 1u;
    writes[1].descriptorType = VK_DESCRIPTOR_TYPE_SAMPLER;
    writes[1].pImageInfo = &samp_info;
    st->pfn_update_ds(st->device, 2u, writes, 0u, NULL);
    return 0;
}

static int ensure_post_targets(LinuxGpuState *st, uint32_t w, uint32_t h, uint32_t fmt) {
    if (!st->device || !st->post_dsl || !st->post_sampler) return -1;
    if (st->post_width == w && st->post_height == h && st->post_format == fmt && st->blur_a.image) {
        return 0;
    }
    if (st->pfn_wait_idle) st->pfn_wait_idle(st->device);
    destroy_post_targets(st);

    uint32_t total_sets = 2u + MAX_LAYER_DEPTH;
    VkDescriptorPoolSize sizes[2] = {
        { VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, total_sets },
        { VK_DESCRIPTOR_TYPE_SAMPLER, total_sets },
    };
    VkDescriptorPoolCreateInfo dpci = {0};
    dpci.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
    dpci.maxSets = total_sets;
    dpci.poolSizeCount = 2u;
    dpci.pPoolSizes = sizes;
    if (st->pfn_create_dp(st->device, &dpci, NULL, &st->post_dp) != VK_SUCCESS) return -2;

    if (create_offscreen_target(st, &st->blur_a, w, h, fmt) != 0) return -3;
    if (create_offscreen_target(st, &st->blur_b, w, h, fmt) != 0) return -4;
    for (uint32_t i = 0; i < MAX_LAYER_DEPTH; i++) {
        if (create_offscreen_target(st, &st->layer_pool[i], w, h, fmt) != 0) return -5;
    }
    st->post_width = w;
    st->post_height = h;
    st->post_format = fmt;
    return 0;
}

static int create_post_pipelines(LinuxGpuState *st) {
    if (!st->device || !st->pfn_create_shader || !st->pfn_create_sampler || !st->pfn_create_pipes) return 0;

    VkShaderModuleCreateInfo vci = { VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO, NULL, 0, sizeof(k_post_vert_spv), k_post_vert_spv };
    VkShaderModuleCreateInfo fci = { VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO, NULL, 0, sizeof(k_post_frag_spv), k_post_frag_spv };
    if (st->pfn_create_shader(st->device, &vci, NULL, &st->post_vert_mod) != VK_SUCCESS) return -1;
    if (st->pfn_create_shader(st->device, &fci, NULL, &st->post_frag_mod) != VK_SUCCESS) return -2;

    VkSamplerCreateInfo sci = {0};
    sci.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO;
    sci.magFilter = VK_FILTER_LINEAR;
    sci.minFilter = VK_FILTER_LINEAR;
    sci.mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST;
    sci.addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    sci.addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    sci.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    if (st->pfn_create_sampler(st->device, &sci, NULL, &st->post_sampler) != VK_SUCCESS) return -3;

    VkDescriptorSetLayoutBinding bindings[2];
    memset(bindings, 0, sizeof(bindings));
    bindings[0].binding = 0u;
    bindings[0].descriptorType = VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE;
    bindings[0].descriptorCount = 1u;
    bindings[0].stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;
    bindings[1].binding = 1u;
    bindings[1].descriptorType = VK_DESCRIPTOR_TYPE_SAMPLER;
    bindings[1].descriptorCount = 1u;
    bindings[1].stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;

    VkDescriptorSetLayoutCreateInfo dslci = {0};
    dslci.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
    dslci.bindingCount = 2u;
    dslci.pBindings = bindings;
    if (st->pfn_create_dsl(st->device, &dslci, NULL, &st->post_dsl) != VK_SUCCESS) return -4;

    VkPushConstantRange pcr = { VK_SHADER_STAGE_FRAGMENT_BIT, 0u, (uint32_t)sizeof(PostParams) };
    VkPipelineLayoutCreateInfo plci = {0};
    plci.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
    plci.setLayoutCount = 1u;
    plci.pSetLayouts = &st->post_dsl;
    plci.pushConstantRangeCount = 1u;
    plci.pPushConstantRanges = &pcr;
    if (st->pfn_create_pl(st->device, &plci, NULL, &st->post_pl) != VK_SUCCESS) return -5;

    VkPipelineShaderStageCreateInfo stages[2];
    memset(stages, 0, sizeof(stages));
    stages[0].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    stages[0].stage = VK_SHADER_STAGE_VERTEX_BIT;
    stages[0].module = st->post_vert_mod;
    stages[0].pName = "main";
    stages[1].sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    stages[1].stage = VK_SHADER_STAGE_FRAGMENT_BIT;
    stages[1].module = st->post_frag_mod;
    stages[1].pName = "main";

    VkPipelineVertexInputStateCreateInfo vi = {0};
    vi.sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO;
    VkPipelineInputAssemblyStateCreateInfo ia = {0};
    ia.sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO;
    ia.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
    VkPipelineViewportStateCreateInfo vp = {0};
    vp.sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO;
    vp.viewportCount = 1u;
    vp.scissorCount = 1u;
    VkPipelineRasterizationStateCreateInfo rs = {0};
    rs.sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO;
    rs.polygonMode = VK_POLYGON_MODE_FILL;
    rs.cullMode = VK_CULL_MODE_NONE;
    rs.frontFace = VK_FRONT_FACE_CLOCKWISE;
    rs.lineWidth = 1.0f;
    VkPipelineMultisampleStateCreateInfo ms = {0};
    ms.sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO;
    ms.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;
    VkPipelineDepthStencilStateCreateInfo ds_off = {0};
    ds_off.sType = VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO;
    uint32_t dyn_states[2] = { VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR };
    VkPipelineDynamicStateCreateInfo dyn = {0};
    dyn.sType = VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO;
    dyn.dynamicStateCount = 2u;
    dyn.pDynamicStates = dyn_states;

    uint32_t color_fmt = st->swap_format ? st->swap_format : VK_FORMAT_R8G8B8A8_UNORM;
    VkPipelineRenderingCreateInfo prci_copy = {0};
    prci_copy.sType = VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO;
    prci_copy.colorAttachmentCount = 1u;
    prci_copy.pColorAttachmentFormats = &color_fmt;

    VkPipelineRenderingCreateInfo prci_blend = prci_copy;
    prci_blend.depthAttachmentFormat = VK_FORMAT_D32_SFLOAT;

    VkPipelineColorBlendAttachmentState cba_copy = {0};
    cba_copy.blendEnable = VK_FALSE;
    cba_copy.colorWriteMask = 0xFu;
    VkPipelineColorBlendStateCreateInfo cb_copy = {0};
    cb_copy.sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO;
    cb_copy.attachmentCount = 1u;
    cb_copy.pAttachments = &cba_copy;

    VkPipelineColorBlendAttachmentState cba_blend = {0};
    cba_blend.blendEnable = VK_TRUE;
    cba_blend.srcColorBlendFactor = VK_BLEND_FACTOR_ONE;
    cba_blend.dstColorBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
    cba_blend.colorBlendOp = VK_BLEND_OP_ADD;
    cba_blend.srcAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
    cba_blend.dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
    cba_blend.alphaBlendOp = VK_BLEND_OP_ADD;
    cba_blend.colorWriteMask = 0xFu;
    VkPipelineColorBlendStateCreateInfo cb_blend = {0};
    cb_blend.sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO;
    cb_blend.attachmentCount = 1u;
    cb_blend.pAttachments = &cba_blend;

    VkGraphicsPipelineCreateInfo gp_copy = {0};
    gp_copy.sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO;
    gp_copy.pNext = &prci_copy;
    gp_copy.stageCount = 2u;
    gp_copy.pStages = stages;
    gp_copy.pVertexInputState = &vi;
    gp_copy.pInputAssemblyState = &ia;
    gp_copy.pViewportState = &vp;
    gp_copy.pRasterizationState = &rs;
    gp_copy.pMultisampleState = &ms;
    gp_copy.pDepthStencilState = &ds_off;
    gp_copy.pColorBlendState = &cb_copy;
    gp_copy.pDynamicState = &dyn;
    gp_copy.layout = st->post_pl;

    VkGraphicsPipelineCreateInfo gp_blend = gp_copy;
    gp_blend.pNext = &prci_blend;
    gp_blend.pColorBlendState = &cb_blend;

    VkGraphicsPipelineCreateInfo infos[2] = { gp_copy, gp_blend };
    VkPipeline out_pipes[2] = { 0, 0 };
    if (st->pfn_create_pipes(st->device, 0, 2u, infos, NULL, out_pipes) != VK_SUCCESS) return -6;
    st->pipe_post_copy = out_pipes[0];
    st->pipe_post_blend = out_pipes[1];
    return 0;
}

static void barrier_image(
    LinuxGpuState *st,
    VkCommandBuffer cmd,
    VkImage img,
    uint32_t aspect,
    uint32_t old_layout,
    uint32_t new_layout,
    VkFlags64 src_stage,
    VkFlags64 src_access,
    VkFlags64 dst_stage,
    VkFlags64 dst_access)
{
    VkImageMemoryBarrier2 b = {0};
    b.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2;
    b.srcStageMask = src_stage;
    b.srcAccessMask = src_access;
    b.dstStageMask = dst_stage;
    b.dstAccessMask = dst_access;
    b.oldLayout = old_layout;
    b.newLayout = new_layout;
    b.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    b.image = img;
    b.subresourceRange.aspectMask = aspect;
    b.subresourceRange.levelCount = 1u;
    b.subresourceRange.layerCount = 1u;
    VkDependencyInfo dep = {0};
    dep.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO;
    dep.imageMemoryBarrierCount = 1u;
    dep.pImageMemoryBarriers = &b;
    st->pfn_cmd_barrier2(cmd, &dep);
}

static float bits_to_f32(uint32_t bits) {
    float v = 0.0f;
    memcpy(&v, &bits, sizeof(v));
    return v;
}

static void flush_uber_batch(
    LinuxGpuState *st,
    VkCommandBuffer cmd,
    uint32_t batch_start,
    uint32_t batch_count,
    float viewport_w,
    float viewport_h,
    float scale_factor)
{
    if (batch_count == 0u) return;
    st->pfn_cmd_bind_ds(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, st->pipe_layout, 0u, 1u, &st->desc_set, 0u, NULL);
    PushGlobals pc = { viewport_w, viewport_h, scale_factor, 1.0f / 262144.0f, 1u };
    st->pfn_cmd_bind_pipe(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, st->pipe_opaque);
    st->pfn_cmd_push(cmd, st->pipe_layout, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0u, (uint32_t)sizeof(pc), &pc);
    st->pfn_cmd_draw(cmd, 4u, batch_count, 0u, batch_start);

    pc.opaque_pass = 0u;
    st->pfn_cmd_bind_pipe(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, st->pipe_alpha);
    st->pfn_cmd_push(cmd, st->pipe_layout, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0u, (uint32_t)sizeof(pc), &pc);
    st->pfn_cmd_draw(cmd, 4u, batch_count, 0u, batch_start);
}

// Unified multi-pass Vulkan 1.3 recorder used by both live swapchain and offscreen readback.
// Leaves `root_img` in VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL on return.
static void record_scene_passes(
    LinuxGpuState *st,
    VkCommandBuffer cmd,
    VkImage root_img,
    VkImageView root_view,
    VkImage depth_img,
    VkImageView depth_view,
    VkExtent2D extent,
    uint32_t color_fmt,
    const uint32_t *instances_ptr,
    uint32_t inst_count,
    float viewport_w,
    float viewport_h,
    float scale_factor,
    uint32_t bg_rgba)
{
    int has_special = 0;
    for (uint32_t i = 0; i < inst_count; i++) {
        uint32_t kind = instances_ptr[(uint64_t)i * 32u + 17u];
        if (kind == KIND_BACKDROP_BLUR || kind == KIND_LAYER || kind == KIND_LAYER_END) {
            has_special = 1;
            break;
        }
    }
    int can_multipass = has_special && st->pipe_post_copy && st->pipe_post_blend && st->pfn_cmd_copy_image
        && (ensure_post_targets(st, extent.width, extent.height, color_fmt) == 0);

    barrier_image(st, cmd, root_img, VK_IMAGE_ASPECT_COLOR_BIT,
        VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
        VK_PIPELINE_STAGE_2_TOP_OF_PIPE_BIT, 0,
        VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT, VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT);
    barrier_image(st, cmd, depth_img, VK_IMAGE_ASPECT_DEPTH_BIT,
        VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL,
        VK_PIPELINE_STAGE_2_TOP_OF_PIPE_BIT, 0,
        VK_PIPELINE_STAGE_2_EARLY_FRAGMENT_TESTS_BIT, VK_ACCESS_2_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT);

    VkViewport vp = { 0.0f, 0.0f, (float)extent.width, (float)extent.height, 0.0f, 1.0f };
    VkRect2D sc = { { 0, 0 }, extent };

    VkRenderingAttachmentInfo color_att = {0};
    color_att.sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO;
    color_att.imageView = root_view;
    color_att.imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    color_att.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
    color_att.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    color_att.clearValue.float32[0] = (float)((bg_rgba >> 24) & 0xFFu) / 255.0f;
    color_att.clearValue.float32[1] = (float)((bg_rgba >> 16) & 0xFFu) / 255.0f;
    color_att.clearValue.float32[2] = (float)((bg_rgba >> 8) & 0xFFu) / 255.0f;
    color_att.clearValue.float32[3] = (float)(bg_rgba & 0xFFu) / 255.0f;

    VkRenderingAttachmentInfo depth_att = {0};
    depth_att.sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO;
    depth_att.imageView = depth_view;
    depth_att.imageLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
    depth_att.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
    depth_att.storeOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
    depth_att.clearValue.depthStencil.depth = 1.0f;

    VkRenderingInfo rinfo = {0};
    rinfo.sType = VK_STRUCTURE_TYPE_RENDERING_INFO;
    rinfo.renderArea.extent = extent;
    rinfo.layerCount = 1u;
    rinfo.colorAttachmentCount = 1u;
    rinfo.pColorAttachments = &color_att;
    rinfo.pDepthAttachment = &depth_att;
    st->pfn_cmd_begin_rendering(cmd, &rinfo);
    st->pfn_cmd_viewport(cmd, 0u, 1u, &vp);
    st->pfn_cmd_scissor(cmd, 0u, 1u, &sc);

    if (!can_multipass) {
        flush_uber_batch(st, cmd, 0u, inst_count, viewport_w, viewport_h, scale_factor);
        st->pfn_cmd_end_rendering(cmd);
        return;
    }

    // Active render-target stack for nested KIND_LAYER / KIND_LAYER_END.
    VkImage stack_img[MAX_LAYER_DEPTH + 1u];
    VkImageView stack_view[MAX_LAYER_DEPTH + 1u];
    float stack_opacity[MAX_LAYER_DEPTH + 1u];
    uint32_t stack_top = 0u;
    stack_img[0] = root_img;
    stack_view[0] = root_view;
    stack_opacity[0] = 1.0f;

    uint32_t batch_start = 0u;
    for (uint32_t i = 0; i < inst_count; i++) {
        const uint32_t *w = instances_ptr + (uint64_t)i * 32u;
        uint32_t kind = w[17];
        if (kind != KIND_BACKDROP_BLUR && kind != KIND_LAYER && kind != KIND_LAYER_END) {
            continue;
        }
        flush_uber_batch(st, cmd, batch_start, i - batch_start, viewport_w, viewport_h, scale_factor);
        batch_start = i + 1u;

        if (kind == KIND_BACKDROP_BLUR) {
            VkImage cur_img = stack_img[stack_top];
            VkImageView cur_view = stack_view[stack_top];
            st->pfn_cmd_end_rendering(cmd);

            // 1. Copy active target -> blur_a.
            barrier_image(st, cmd, cur_img, VK_IMAGE_ASPECT_COLOR_BIT,
                VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT, VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT,
                VK_PIPELINE_STAGE_2_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_READ_BIT);
            barrier_image(st, cmd, st->blur_a.image, VK_IMAGE_ASPECT_COLOR_BIT,
                VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                VK_PIPELINE_STAGE_2_TOP_OF_PIPE_BIT, 0,
                VK_PIPELINE_STAGE_2_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT);

            VkImageCopy icopy = {0};
            icopy.srcSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
            icopy.srcSubresource.layerCount = 1u;
            icopy.dstSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
            icopy.dstSubresource.layerCount = 1u;
            icopy.extent.width = extent.width;
            icopy.extent.height = extent.height;
            icopy.extent.depth = 1u;
            st->pfn_cmd_copy_image(cmd, cur_img, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                st->blur_a.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1u, &icopy);

            // 2. Horizontal blur: blur_a -> blur_b.
            barrier_image(st, cmd, st->blur_a.image, VK_IMAGE_ASPECT_COLOR_BIT,
                VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                VK_PIPELINE_STAGE_2_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_WRITE_BIT,
                VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
            barrier_image(st, cmd, st->blur_b.image, VK_IMAGE_ASPECT_COLOR_BIT,
                VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                VK_PIPELINE_STAGE_2_TOP_OF_PIPE_BIT, 0,
                VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT, VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT);

            VkRenderingAttachmentInfo b_att = {0};
            b_att.sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO;
            b_att.imageView = st->blur_b.view;
            b_att.imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
            b_att.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
            b_att.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
            VkRenderingInfo brinfo = {0};
            brinfo.sType = VK_STRUCTURE_TYPE_RENDERING_INFO;
            brinfo.renderArea.extent = extent;
            brinfo.layerCount = 1u;
            brinfo.colorAttachmentCount = 1u;
            brinfo.pColorAttachments = &b_att;
            st->pfn_cmd_begin_rendering(cmd, &brinfo);
            st->pfn_cmd_viewport(cmd, 0u, 1u, &vp);
            st->pfn_cmd_scissor(cmd, 0u, 1u, &sc);

            PostParams pp = {0};
            pp.rect[0] = bits_to_f32(w[0]);
            pp.rect[1] = bits_to_f32(w[1]);
            pp.rect[2] = bits_to_f32(w[2]);
            pp.rect[3] = bits_to_f32(w[3]);
            pp.radii[0] = bits_to_f32(w[4]);
            pp.radii[1] = bits_to_f32(w[5]);
            pp.radii[2] = bits_to_f32(w[6]);
            pp.radii[3] = bits_to_f32(w[7]);
            pp.viewport_w = viewport_w;
            pp.viewport_h = viewport_h;
            pp.scale_factor = scale_factor;
            pp.sigma = bits_to_f32(w[18]);
            pp.mode = 0u;
            st->pfn_cmd_bind_pipe(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, st->pipe_post_copy);
            st->pfn_cmd_bind_ds(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, st->post_pl, 0u, 1u, &st->blur_a.desc_set, 0u, NULL);
            st->pfn_cmd_push(cmd, st->post_pl, VK_SHADER_STAGE_FRAGMENT_BIT, 0u, (uint32_t)sizeof(pp), &pp);
            st->pfn_cmd_draw(cmd, 3u, 1u, 0u, 0u);
            st->pfn_cmd_end_rendering(cmd);

            // 3. Vertical blur masked by rounded-box SDF: blur_b -> cur_img (LOAD_OP_LOAD).
            barrier_image(st, cmd, st->blur_b.image, VK_IMAGE_ASPECT_COLOR_BIT,
                VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT, VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT,
                VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);
            barrier_image(st, cmd, cur_img, VK_IMAGE_ASPECT_COLOR_BIT,
                VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                VK_PIPELINE_STAGE_2_TRANSFER_BIT, VK_ACCESS_2_TRANSFER_READ_BIT,
                VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT, VK_ACCESS_2_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT);

            color_att.imageView = cur_view;
            color_att.loadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
            depth_att.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
            st->pfn_cmd_begin_rendering(cmd, &rinfo);
            st->pfn_cmd_viewport(cmd, 0u, 1u, &vp);
            st->pfn_cmd_scissor(cmd, 0u, 1u, &sc);
            pp.mode = 1u;
            st->pfn_cmd_bind_pipe(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, st->pipe_post_blend);
            st->pfn_cmd_bind_ds(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, st->post_pl, 0u, 1u, &st->blur_b.desc_set, 0u, NULL);
            st->pfn_cmd_push(cmd, st->post_pl, VK_SHADER_STAGE_FRAGMENT_BIT, 0u, (uint32_t)sizeof(pp), &pp);
            st->pfn_cmd_draw(cmd, 3u, 1u, 0u, 0u);
        } else if (kind == KIND_LAYER && stack_top < MAX_LAYER_DEPTH) {
            st->pfn_cmd_end_rendering(cmd);
            OffscreenTarget *lt = &st->layer_pool[stack_top];
            stack_top += 1u;
            stack_img[stack_top] = lt->image;
            stack_view[stack_top] = lt->view;
            stack_opacity[stack_top] = bits_to_f32(w[18]);

            barrier_image(st, cmd, lt->image, VK_IMAGE_ASPECT_COLOR_BIT,
                VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                VK_PIPELINE_STAGE_2_TOP_OF_PIPE_BIT, 0,
                VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT, VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT);

            color_att.imageView = lt->view;
            color_att.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
            color_att.clearValue.float32[0] = 0.0f;
            color_att.clearValue.float32[1] = 0.0f;
            color_att.clearValue.float32[2] = 0.0f;
            color_att.clearValue.float32[3] = 0.0f;
            depth_att.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
            st->pfn_cmd_begin_rendering(cmd, &rinfo);
            st->pfn_cmd_viewport(cmd, 0u, 1u, &vp);
            st->pfn_cmd_scissor(cmd, 0u, 1u, &sc);
        } else if (kind == KIND_LAYER_END && stack_top > 0u) {
            st->pfn_cmd_end_rendering(cmd);
            float layer_op = stack_opacity[stack_top];
            stack_top -= 1u;
            OffscreenTarget *lt = &st->layer_pool[stack_top];

            barrier_image(st, cmd, lt->image, VK_IMAGE_ASPECT_COLOR_BIT,
                VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT, VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT,
                VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT, VK_ACCESS_2_SHADER_SAMPLED_READ_BIT);

            color_att.imageView = stack_view[stack_top];
            color_att.loadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
            depth_att.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
            st->pfn_cmd_begin_rendering(cmd, &rinfo);
            st->pfn_cmd_viewport(cmd, 0u, 1u, &vp);
            st->pfn_cmd_scissor(cmd, 0u, 1u, &sc);

            PostParams pp = {0};
            pp.viewport_w = viewport_w;
            pp.viewport_h = viewport_h;
            pp.scale_factor = scale_factor;
            pp.sigma = layer_op;
            pp.mode = 2u;
            st->pfn_cmd_bind_pipe(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, st->pipe_post_blend);
            st->pfn_cmd_bind_ds(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, st->post_pl, 0u, 1u, &lt->desc_set, 0u, NULL);
            st->pfn_cmd_push(cmd, st->post_pl, VK_SHADER_STAGE_FRAGMENT_BIT, 0u, (uint32_t)sizeof(pp), &pp);
            st->pfn_cmd_draw(cmd, 3u, 1u, 0u, 0u);
        }
    }

    flush_uber_batch(st, cmd, batch_start, inst_count - batch_start, viewport_w, viewport_h, scale_factor);
    st->pfn_cmd_end_rendering(cmd);
}

static void load_device_procs(LinuxGpuState *st) {
    VkDevice d = st->device;
    st->pfn_destroy_device      = (PFN_vkDestroyDevice)vkGetDeviceProcAddr(d, "vkDestroyDevice");
    st->pfn_wait_idle           = (PFN_vkDeviceWaitIdle)vkGetDeviceProcAddr(d, "vkDeviceWaitIdle");
    st->pfn_create_swapchain    = (PFN_vkCreateSwapchainKHR)vkGetDeviceProcAddr(d, "vkCreateSwapchainKHR");
    st->pfn_destroy_swapchain   = (PFN_vkDestroySwapchainKHR)vkGetDeviceProcAddr(d, "vkDestroySwapchainKHR");
    st->pfn_get_swap_images     = (PFN_vkGetSwapchainImagesKHR)vkGetDeviceProcAddr(d, "vkGetSwapchainImagesKHR");
    st->pfn_acquire_next        = (PFN_vkAcquireNextImageKHR)vkGetDeviceProcAddr(d, "vkAcquireNextImageKHR");
    st->pfn_present             = (PFN_vkQueuePresentKHR)vkGetDeviceProcAddr(d, "vkQueuePresentKHR");
    st->pfn_create_image        = (PFN_vkCreateImage)vkGetDeviceProcAddr(d, "vkCreateImage");
    st->pfn_destroy_image       = (PFN_vkDestroyImage)vkGetDeviceProcAddr(d, "vkDestroyImage");
    st->pfn_img_mem_req         = (PFN_vkGetImageMemoryRequirements)vkGetDeviceProcAddr(d, "vkGetImageMemoryRequirements");
    st->pfn_bind_img_mem        = (PFN_vkBindImageMemory)vkGetDeviceProcAddr(d, "vkBindImageMemory");
    st->pfn_create_view         = (PFN_vkCreateImageView)vkGetDeviceProcAddr(d, "vkCreateImageView");
    st->pfn_destroy_view        = (PFN_vkDestroyImageView)vkGetDeviceProcAddr(d, "vkDestroyImageView");
    st->pfn_create_buffer       = (PFN_vkCreateBuffer)vkGetDeviceProcAddr(d, "vkCreateBuffer");
    st->pfn_destroy_buffer      = (PFN_vkDestroyBuffer)vkGetDeviceProcAddr(d, "vkDestroyBuffer");
    st->pfn_buf_mem_req         = (PFN_vkGetBufferMemoryRequirements)vkGetDeviceProcAddr(d, "vkGetBufferMemoryRequirements");
    st->pfn_bind_buf_mem        = (PFN_vkBindBufferMemory)vkGetDeviceProcAddr(d, "vkBindBufferMemory");
    st->pfn_alloc_mem           = (PFN_vkAllocateMemory)vkGetDeviceProcAddr(d, "vkAllocateMemory");
    st->pfn_free_mem            = (PFN_vkFreeMemory)vkGetDeviceProcAddr(d, "vkFreeMemory");
    st->pfn_map_mem             = (PFN_vkMapMemory)vkGetDeviceProcAddr(d, "vkMapMemory");
    st->pfn_unmap_mem           = (PFN_vkUnmapMemory)vkGetDeviceProcAddr(d, "vkUnmapMemory");
    st->pfn_create_shader       = (PFN_vkCreateShaderModule)vkGetDeviceProcAddr(d, "vkCreateShaderModule");
    st->pfn_destroy_shader      = (PFN_vkDestroyShaderModule)vkGetDeviceProcAddr(d, "vkDestroyShaderModule");
    st->pfn_create_dsl          = (PFN_vkCreateDescriptorSetLayout)vkGetDeviceProcAddr(d, "vkCreateDescriptorSetLayout");
    st->pfn_destroy_dsl         = (PFN_vkDestroyDescriptorSetLayout)vkGetDeviceProcAddr(d, "vkDestroyDescriptorSetLayout");
    st->pfn_create_dp           = (PFN_vkCreateDescriptorPool)vkGetDeviceProcAddr(d, "vkCreateDescriptorPool");
    st->pfn_destroy_dp          = (PFN_vkDestroyDescriptorPool)vkGetDeviceProcAddr(d, "vkDestroyDescriptorPool");
    st->pfn_alloc_ds            = (PFN_vkAllocateDescriptorSets)vkGetDeviceProcAddr(d, "vkAllocateDescriptorSets");
    st->pfn_update_ds           = (PFN_vkUpdateDescriptorSets)vkGetDeviceProcAddr(d, "vkUpdateDescriptorSets");
    st->pfn_create_pl           = (PFN_vkCreatePipelineLayout)vkGetDeviceProcAddr(d, "vkCreatePipelineLayout");
    st->pfn_destroy_pl          = (PFN_vkDestroyPipelineLayout)vkGetDeviceProcAddr(d, "vkDestroyPipelineLayout");
    st->pfn_create_pipes        = (PFN_vkCreateGraphicsPipelines)vkGetDeviceProcAddr(d, "vkCreateGraphicsPipelines");
    st->pfn_destroy_pipe        = (PFN_vkDestroyPipeline)vkGetDeviceProcAddr(d, "vkDestroyPipeline");
    st->pfn_create_cp           = (PFN_vkCreateCommandPool)vkGetDeviceProcAddr(d, "vkCreateCommandPool");
    st->pfn_destroy_cp          = (PFN_vkDestroyCommandPool)vkGetDeviceProcAddr(d, "vkDestroyCommandPool");
    st->pfn_alloc_cb            = (PFN_vkAllocateCommandBuffers)vkGetDeviceProcAddr(d, "vkAllocateCommandBuffers");
    st->pfn_reset_cb            = (PFN_vkResetCommandBuffer)vkGetDeviceProcAddr(d, "vkResetCommandBuffer");
    st->pfn_begin_cb            = (PFN_vkBeginCommandBuffer)vkGetDeviceProcAddr(d, "vkBeginCommandBuffer");
    st->pfn_end_cb              = (PFN_vkEndCommandBuffer)vkGetDeviceProcAddr(d, "vkEndCommandBuffer");
    st->pfn_create_sem          = (PFN_vkCreateSemaphore)vkGetDeviceProcAddr(d, "vkCreateSemaphore");
    st->pfn_destroy_sem         = (PFN_vkDestroySemaphore)vkGetDeviceProcAddr(d, "vkDestroySemaphore");
    st->pfn_create_fence        = (PFN_vkCreateFence)vkGetDeviceProcAddr(d, "vkCreateFence");
    st->pfn_destroy_fence       = (PFN_vkDestroyFence)vkGetDeviceProcAddr(d, "vkDestroyFence");
    st->pfn_wait_fences         = (PFN_vkWaitForFences)vkGetDeviceProcAddr(d, "vkWaitForFences");
    st->pfn_reset_fences        = (PFN_vkResetFences)vkGetDeviceProcAddr(d, "vkResetFences");
    st->pfn_queue_submit        = (PFN_vkQueueSubmit)vkGetDeviceProcAddr(d, "vkQueueSubmit");
    st->pfn_cmd_barrier2        = (PFN_vkCmdPipelineBarrier2)vkGetDeviceProcAddr(d, "vkCmdPipelineBarrier2");
    st->pfn_cmd_begin_rendering = (PFN_vkCmdBeginRendering)vkGetDeviceProcAddr(d, "vkCmdBeginRendering");
    st->pfn_cmd_end_rendering   = (PFN_vkCmdEndRendering)vkGetDeviceProcAddr(d, "vkCmdEndRendering");
    st->pfn_cmd_bind_pipe       = (PFN_vkCmdBindPipeline)vkGetDeviceProcAddr(d, "vkCmdBindPipeline");
    st->pfn_cmd_bind_ds         = (PFN_vkCmdBindDescriptorSets)vkGetDeviceProcAddr(d, "vkCmdBindDescriptorSets");
    st->pfn_cmd_push            = (PFN_vkCmdPushConstants)vkGetDeviceProcAddr(d, "vkCmdPushConstants");
    st->pfn_cmd_viewport        = (PFN_vkCmdSetViewport)vkGetDeviceProcAddr(d, "vkCmdSetViewport");
    st->pfn_cmd_scissor         = (PFN_vkCmdSetScissor)vkGetDeviceProcAddr(d, "vkCmdSetScissor");
    st->pfn_create_sampler      = (PFN_vkCreateSampler)vkGetDeviceProcAddr(d, "vkCreateSampler");
    st->pfn_destroy_sampler     = (PFN_vkDestroySampler)vkGetDeviceProcAddr(d, "vkDestroySampler");
    st->pfn_cmd_draw            = (PFN_vkCmdDraw)vkGetDeviceProcAddr(d, "vkCmdDraw");
    st->pfn_cmd_copy_image      = (PFN_vkCmdCopyImage)vkGetDeviceProcAddr(d, "vkCmdCopyImage");
    st->pfn_cmd_copy_img_to_buf = (PFN_vkCmdCopyImageToBuffer)vkGetDeviceProcAddr(d, "vkCmdCopyImageToBuffer");
}

// ============================================================================
// Exported FFI functions (`hling_` prefix)
// ============================================================================

void *hling_create(
    uint64_t wl_display_ptr,
    uint64_t wl_surface_ptr,
    uint32_t width,
    uint32_t height,
    const uint8_t *vert_spv_ptr, uint64_t vert_spv_len,
    const uint8_t *frag_spv_ptr, uint64_t frag_spv_len)
{
    LinuxGpuState *st = (LinuxGpuState *)calloc(1, sizeof(LinuxGpuState));
    if (!st) return NULL;
    st->width = width ? width : 800u;
    st->height = height ? height : 600u;

    uint32_t api_ver = VK_MAKE_API_VERSION(0, 1, 3, 0);
    if (vkEnumerateInstanceVersion(&api_ver) == VK_SUCCESS) {
        st->api_version = api_ver;
    }

    VkApplicationInfo app = {0};
    app.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO;
    app.pApplicationName = "hirsel-ui";
    app.applicationVersion = 1;
    app.pEngineName = "hirsel-ui-vk13";
    app.engineVersion = 1;
    app.apiVersion = VK_MAKE_API_VERSION(0, 1, 3, 0);

    const char *exts[2] = { "VK_KHR_surface", "VK_KHR_wayland_surface" };
    VkInstanceCreateInfo ici = {0};
    ici.sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO;
    ici.pApplicationInfo = &app;
    if (wl_display_ptr != 0 && wl_surface_ptr != 0) {
        ici.enabledExtensionCount = 2;
        ici.ppEnabledExtensionNames = exts;
    }

    if (vkCreateInstance(&ici, NULL, &st->instance) != VK_SUCCESS) {
        free(st);
        return NULL;
    }

    st->pfn_destroy_instance = (PFN_vkDestroyInstance)vkGetInstanceProcAddr(st->instance, "vkDestroyInstance");
    st->pfn_destroy_surface  = (PFN_vkDestroySurfaceKHR)vkGetInstanceProcAddr(st->instance, "vkDestroySurfaceKHR");
    st->pfn_surf_caps        = (PFN_vkGetPhysicalDeviceSurfaceCapabilitiesKHR)vkGetInstanceProcAddr(st->instance, "vkGetPhysicalDeviceSurfaceCapabilitiesKHR");
    st->pfn_surf_fmts        = (PFN_vkGetPhysicalDeviceSurfaceFormatsKHR)vkGetInstanceProcAddr(st->instance, "vkGetPhysicalDeviceSurfaceFormatsKHR");
    st->pfn_surf_modes       = (PFN_vkGetPhysicalDeviceSurfacePresentModesKHR)vkGetInstanceProcAddr(st->instance, "vkGetPhysicalDeviceSurfacePresentModesKHR");

    PFN_vkEnumeratePhysicalDevices pfn_enum =
        (PFN_vkEnumeratePhysicalDevices)vkGetInstanceProcAddr(st->instance, "vkEnumeratePhysicalDevices");
    PFN_vkGetPhysicalDeviceQueueFamilyProperties pfn_qfp =
        (PFN_vkGetPhysicalDeviceQueueFamilyProperties)vkGetInstanceProcAddr(st->instance, "vkGetPhysicalDeviceQueueFamilyProperties");
    PFN_vkGetPhysicalDeviceMemoryProperties pfn_mp =
        (PFN_vkGetPhysicalDeviceMemoryProperties)vkGetInstanceProcAddr(st->instance, "vkGetPhysicalDeviceMemoryProperties");
    PFN_vkGetPhysicalDeviceSurfaceSupportKHR pfn_ssup =
        (PFN_vkGetPhysicalDeviceSurfaceSupportKHR)vkGetInstanceProcAddr(st->instance, "vkGetPhysicalDeviceSurfaceSupportKHR");
    PFN_vkCreateDevice pfn_create_dev =
        (PFN_vkCreateDevice)vkGetInstanceProcAddr(st->instance, "vkCreateDevice");

    if (wl_display_ptr != 0 && wl_surface_ptr != 0) {
        PFN_vkCreateWaylandSurfaceKHR pfn_surf =
            (PFN_vkCreateWaylandSurfaceKHR)vkGetInstanceProcAddr(st->instance, "vkCreateWaylandSurfaceKHR");
        if (pfn_surf) {
            VkWaylandSurfaceCreateInfoKHR sci = {0};
            sci.sType = VK_STRUCTURE_TYPE_WAYLAND_SURFACE_CREATE_INFO_KHR;
            sci.display = (void *)(uintptr_t)wl_display_ptr;
            sci.surface = (void *)(uintptr_t)wl_surface_ptr;
            pfn_surf(st->instance, &sci, NULL, &st->surface);
        }
    }

    uint32_t phys_count = 0;
    if (pfn_enum && pfn_enum(st->instance, &phys_count, NULL) == VK_SUCCESS && phys_count > 0) {
        VkPhysicalDevice *devs = (VkPhysicalDevice *)calloc(phys_count, sizeof(VkPhysicalDevice));
        if (devs) {
            if (pfn_enum(st->instance, &phys_count, devs) == VK_SUCCESS && phys_count > 0) {
                st->phys = devs[0];
            }
            free(devs);
        }
    }

    if (st->phys && pfn_qfp && pfn_mp && pfn_create_dev) {
        pfn_mp(st->phys, &st->mem_props);
        uint32_t qcount = 0;
        pfn_qfp(st->phys, &qcount, NULL);
        uint32_t chosen_qf = 0;
        if (qcount > 0) {
            VkQueueFamilyProperties *qps = (VkQueueFamilyProperties *)calloc(qcount, sizeof(VkQueueFamilyProperties));
            if (qps) {
                pfn_qfp(st->phys, &qcount, qps);
                for (uint32_t i = 0; i < qcount; i++) {
                    if (!(qps[i].queueFlags & VK_QUEUE_GRAPHICS_BIT)) continue;
                    VkBool32 sup = VK_TRUE;
                    if (st->surface && pfn_ssup) {
                        pfn_ssup(st->phys, i, st->surface, &sup);
                    }
                    if (sup) {
                        chosen_qf = i;
                        break;
                    }
                }
                free(qps);
            }
        }
        st->queue_family = chosen_qf;

        float prio = 1.0f;
        VkDeviceQueueCreateInfo qci = {0};
        qci.sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO;
        qci.queueFamilyIndex = chosen_qf;
        qci.queueCount = 1;
        qci.pQueuePriorities = &prio;

        VkPhysicalDeviceVulkan13Features feat13 = {0};
        feat13.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES;
        feat13.synchronization2 = VK_TRUE;
        feat13.dynamicRendering = VK_TRUE;

        const char *dev_exts[1] = { "VK_KHR_swapchain" };
        VkDeviceCreateInfo dci = {0};
        dci.sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO;
        dci.pNext = &feat13;
        dci.queueCreateInfoCount = 1;
        dci.pQueueCreateInfos = &qci;
        if (st->surface != 0) {
            dci.enabledExtensionCount = 1;
            dci.ppEnabledExtensionNames = dev_exts;
        }

        if (pfn_create_dev(st->phys, &dci, NULL, &st->device) == VK_SUCCESS) {
            load_device_procs(st);
            PFN_vkGetDeviceQueue pfn_q = (PFN_vkGetDeviceQueue)vkGetDeviceProcAddr(st->device, "vkGetDeviceQueue");
            if (pfn_q) pfn_q(st->device, chosen_qf, 0, &st->queue);

            // Load precompiled SPIR-V shader modules.
            if (st->pfn_create_shader && vert_spv_len >= 4u && (vert_spv_len % 4u) == 0u) {
                VkShaderModuleCreateInfo smci = {0};
                smci.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO;
                smci.codeSize = (size_t)vert_spv_len;
                smci.pCode = (const uint32_t *)vert_spv_ptr;
                st->pfn_create_shader(st->device, &smci, NULL, &st->vert_mod);
            }
            if (st->pfn_create_shader && frag_spv_len >= 4u && (frag_spv_len % 4u) == 0u) {
                VkShaderModuleCreateInfo smci = {0};
                smci.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO;
                smci.codeSize = (size_t)frag_spv_len;
                smci.pCode = (const uint32_t *)frag_spv_ptr;
                st->pfn_create_shader(st->device, &smci, NULL, &st->frag_mod);
            }

            // Descriptor layout: binding 0 = Instance SSBO, binding 1 = OutlineStore SSBO, binding 2 = ImageStore SSBO.
            if (st->pfn_create_dsl && st->pfn_create_dp && st->pfn_alloc_ds && st->pfn_create_pl) {
                VkDescriptorSetLayoutBinding bindings[3];
                memset(bindings, 0, sizeof(bindings));
                bindings[0].binding = 0;
                bindings[0].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
                bindings[0].descriptorCount = 1;
                bindings[0].stageFlags = VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT;
                bindings[1].binding = 1;
                bindings[1].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
                bindings[1].descriptorCount = 1;
                bindings[1].stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;
                bindings[2].binding = 2;
                bindings[2].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
                bindings[2].descriptorCount = 1;
                bindings[2].stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;

                VkDescriptorSetLayoutCreateInfo dslci = {0};
                dslci.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO;
                dslci.bindingCount = 3;
                dslci.pBindings = bindings;
                st->pfn_create_dsl(st->device, &dslci, NULL, &st->desc_layout);

                VkDescriptorPoolSize pool_sz = { VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 3 };
                VkDescriptorPoolCreateInfo dpci = {0};
                dpci.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
                dpci.maxSets = 1;
                dpci.poolSizeCount = 1;
                dpci.pPoolSizes = &pool_sz;
                st->pfn_create_dp(st->device, &dpci, NULL, &st->desc_pool);

                VkDescriptorSetAllocateInfo dsai = {0};
                dsai.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
                dsai.descriptorPool = st->desc_pool;
                dsai.descriptorSetCount = 1;
                dsai.pSetLayouts = &st->desc_layout;
                st->pfn_alloc_ds(st->device, &dsai, &st->desc_set);

                VkPushConstantRange pcr = {
                    VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT,
                    0,
                    (uint32_t)sizeof(PushGlobals),
                };
                VkPipelineLayoutCreateInfo plci = {0};
                plci.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
                plci.setLayoutCount = 1;
                plci.pSetLayouts = &st->desc_layout;
                plci.pushConstantRangeCount = 1;
                plci.pPushConstantRanges = &pcr;
                st->pfn_create_pl(st->device, &plci, NULL, &st->pipe_layout);
            }

            // Command pool, command buffers, and 2-frame sync primitives.
            if (st->pfn_create_cp && st->pfn_alloc_cb && st->pfn_create_sem && st->pfn_create_fence) {
                VkCommandPoolCreateInfo cpci = {0};
                cpci.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO;
                cpci.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
                cpci.queueFamilyIndex = chosen_qf;
                if (st->pfn_create_cp(st->device, &cpci, NULL, &st->cmd_pool) == VK_SUCCESS) {
                    VkCommandBufferAllocateInfo cbai = {0};
                    cbai.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO;
                    cbai.commandPool = st->cmd_pool;
                    cbai.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
                    cbai.commandBufferCount = MAX_FRAMES_IN_FLIGHT;
                    st->pfn_alloc_cb(st->device, &cbai, st->cmd_bufs);
                }
                VkSemaphoreCreateInfo smci = { VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO, NULL, 0 };
                VkFenceCreateInfo fci = { VK_STRUCTURE_TYPE_FENCE_CREATE_INFO, NULL, VK_FENCE_CREATE_SIGNALED_BIT };
                for (uint32_t i = 0; i < MAX_FRAMES_IN_FLIGHT; i++) {
                    st->pfn_create_sem(st->device, &smci, NULL, &st->img_avail[i]);
                    st->pfn_create_sem(st->device, &smci, NULL, &st->render_done[i]);
                    st->pfn_create_fence(st->device, &fci, NULL, &st->in_flight[i]);
                }
            }

            ensure_mapped_buffer(st, &st->instance_ssbo, 262144u);
            ensure_mapped_buffer(st, &st->outline_ssbo, 65536u);
            ensure_mapped_buffer(st, &st->image_ssbo, 65536u);
            if (st->surface != 0) {
                create_swapchain_resources(st);
            }
            create_graphics_pipelines(st);
            create_post_pipelines(st);
        }
    }

    return st;
}

void hling_destroy(void *gpu) {
    LinuxGpuState *st = (LinuxGpuState *)gpu;
    if (!st) return;
    if (st->device) {
        if (st->pfn_wait_idle) st->pfn_wait_idle(st->device);
        destroy_post_targets(st);
        if (st->pipe_post_copy && st->pfn_destroy_pipe) st->pfn_destroy_pipe(st->device, st->pipe_post_copy, NULL);
        if (st->pipe_post_blend && st->pfn_destroy_pipe) st->pfn_destroy_pipe(st->device, st->pipe_post_blend, NULL);
        if (st->post_pl && st->pfn_destroy_pl) st->pfn_destroy_pl(st->device, st->post_pl, NULL);
        if (st->post_dsl && st->pfn_destroy_dsl) st->pfn_destroy_dsl(st->device, st->post_dsl, NULL);
        if (st->post_sampler && st->pfn_destroy_sampler) st->pfn_destroy_sampler(st->device, st->post_sampler, NULL);
        if (st->pfn_destroy_shader) {
            if (st->post_vert_mod) st->pfn_destroy_shader(st->device, st->post_vert_mod, NULL);
            if (st->post_frag_mod) st->pfn_destroy_shader(st->device, st->post_frag_mod, NULL);
        }
        destroy_swapchain_resources(st);
        destroy_mapped_buffer(st, &st->instance_ssbo);
        destroy_mapped_buffer(st, &st->outline_ssbo);
        destroy_mapped_buffer(st, &st->image_ssbo);
        for (uint32_t i = 0; i < MAX_FRAMES_IN_FLIGHT; i++) {
            if (st->img_avail[i] && st->pfn_destroy_sem) st->pfn_destroy_sem(st->device, st->img_avail[i], NULL);
            if (st->render_done[i] && st->pfn_destroy_sem) st->pfn_destroy_sem(st->device, st->render_done[i], NULL);
            if (st->in_flight[i] && st->pfn_destroy_fence) st->pfn_destroy_fence(st->device, st->in_flight[i], NULL);
        }
        if (st->cmd_pool && st->pfn_destroy_cp) st->pfn_destroy_cp(st->device, st->cmd_pool, NULL);
        if (st->pipe_opaque && st->pfn_destroy_pipe) st->pfn_destroy_pipe(st->device, st->pipe_opaque, NULL);
        if (st->pipe_alpha && st->pfn_destroy_pipe) st->pfn_destroy_pipe(st->device, st->pipe_alpha, NULL);
        if (st->pipe_layout && st->pfn_destroy_pl) st->pfn_destroy_pl(st->device, st->pipe_layout, NULL);
        if (st->desc_pool && st->pfn_destroy_dp) st->pfn_destroy_dp(st->device, st->desc_pool, NULL);
        if (st->desc_layout && st->pfn_destroy_dsl) st->pfn_destroy_dsl(st->device, st->desc_layout, NULL);
        if (st->pfn_destroy_shader) {
            if (st->vert_mod) st->pfn_destroy_shader(st->device, st->vert_mod, NULL);
            if (st->frag_mod) st->pfn_destroy_shader(st->device, st->frag_mod, NULL);
        }
        if (st->pfn_destroy_device) st->pfn_destroy_device(st->device, NULL);
    }
    if (st->surface && st->pfn_destroy_surface && st->instance) {
        st->pfn_destroy_surface(st->instance, st->surface, NULL);
    }
    if (st->instance && st->pfn_destroy_instance) {
        st->pfn_destroy_instance(st->instance, NULL);
    }
    free(st);
}

int32_t hling_resize(void *gpu, uint32_t width, uint32_t height) {
    LinuxGpuState *st = (LinuxGpuState *)gpu;
    if (!st) return -1;
    st->width = width ? width : 1u;
    st->height = height ? height : 1u;
    if (st->device && st->surface) {
        if (st->pfn_wait_idle) st->pfn_wait_idle(st->device);
        return create_swapchain_resources(st);
    }
    return 0;
}

int32_t hling_upload_outlines(void *gpu, const uint32_t *texels_ptr, uint64_t texels_len, uint64_t generation) {
    LinuxGpuState *st = (LinuxGpuState *)gpu;
    if (!st) return -1;
    st->outlines_gen = generation;
    if (!st->device || texels_len == 0u) return 0;

    VkDeviceSize bytes = (VkDeviceSize)texels_len * sizeof(uint32_t);
    int rc = ensure_mapped_buffer(st, &st->outline_ssbo, bytes);
    if (rc != 0) return rc;
    memcpy(st->outline_ssbo.mapped, texels_ptr, (size_t)bytes);
    return 0;
}

int32_t hling_upload_images(void *gpu, const uint32_t *pixels_ptr, uint64_t pixels_len) {
    LinuxGpuState *st = (LinuxGpuState *)gpu;
    if (!st) return -1;
    if (!st->device || pixels_len == 0u) return 0;

    VkDeviceSize bytes = (VkDeviceSize)pixels_len * sizeof(uint32_t);
    int rc = ensure_mapped_buffer(st, &st->image_ssbo, bytes);
    if (rc != 0) return rc;
    memcpy(st->image_ssbo.mapped, pixels_ptr, (size_t)bytes);
    return 0;
}

int32_t hling_submit_frame(
    void *gpu,
    const uint32_t *instances_ptr, uint64_t instances_len,
    float viewport_w, float viewport_h, float scale_factor,
    uint32_t bg_rgba)
{
    LinuxGpuState *st = (LinuxGpuState *)gpu;
    if (!st) return -1;

    uint32_t inst_count = (uint32_t)(instances_len / 32u);
    st->last_instance_count = inst_count;

    // Graceful no-op when running without a live swapchain or SPIR-V pipelines.
    if (!st->device || !st->swapchain || !st->pipe_opaque || !st->pipe_alpha || !st->cmd_bufs[0]) {
        st->frames_submitted += 1u;
        return 0;
    }

    uint32_t slot = st->frame_slot;
    st->pfn_wait_fences(st->device, 1, &st->in_flight[slot], VK_TRUE, ~0ULL);

    uint32_t img_idx = 0;
    VkResult acq = st->pfn_acquire_next(
        st->device, st->swapchain, ~0ULL, st->img_avail[slot], 0, &img_idx);
    if (acq == VK_ERROR_OUT_OF_DATE_KHR) {
        if (st->pfn_wait_idle) st->pfn_wait_idle(st->device);
        create_swapchain_resources(st);
        return 0;
    }
    if (acq != VK_SUCCESS && acq != VK_SUBOPTIMAL_KHR) return (int32_t)acq;

    if (inst_count > 0) {
        VkDeviceSize bytes = (VkDeviceSize)instances_len * sizeof(uint32_t);
        int brc = ensure_mapped_buffer(st, &st->instance_ssbo, bytes);
        if (brc != 0) return brc;
        memcpy(st->instance_ssbo.mapped, instances_ptr, (size_t)bytes);
    }

    st->pfn_reset_fences(st->device, 1, &st->in_flight[slot]);
    VkCommandBuffer cmd = st->cmd_bufs[slot];
    st->pfn_reset_cb(cmd, 0);

    VkCommandBufferBeginInfo cbbi = { VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO, NULL, VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT, NULL };
    st->pfn_begin_cb(cmd, &cbbi);

    uint32_t swap_fmt = st->swap_format ? st->swap_format : VK_FORMAT_B8G8R8A8_UNORM;
    record_scene_passes(
        st, cmd,
        st->swap_images[img_idx], st->swap_views[img_idx],
        st->depth_image, st->depth_view,
        st->swap_extent, swap_fmt,
        instances_ptr, inst_count,
        viewport_w, viewport_h, scale_factor, bg_rgba);

    // Transition swapchain image into PRESENT_SRC_KHR.
    VkImageMemoryBarrier2 post_barrier = {0};
    post_barrier.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2;
    post_barrier.srcStageMask = VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT;
    post_barrier.srcAccessMask = VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT;
    post_barrier.dstStageMask = VK_PIPELINE_STAGE_2_BOTTOM_OF_PIPE_BIT;
    post_barrier.oldLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    post_barrier.newLayout = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;
    post_barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    post_barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    post_barrier.image = st->swap_images[img_idx];
    post_barrier.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    post_barrier.subresourceRange.levelCount = 1;
    post_barrier.subresourceRange.layerCount = 1;

    VkDependencyInfo post_dep = {0};
    post_dep.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO;
    post_dep.imageMemoryBarrierCount = 1;
    post_dep.pImageMemoryBarriers = &post_barrier;
    st->pfn_cmd_barrier2(cmd, &post_dep);
    st->pfn_end_cb(cmd);

    VkFlags wait_stage = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
    VkSubmitInfo si = {0};
    si.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
    si.waitSemaphoreCount = 1;
    si.pWaitSemaphores = &st->img_avail[slot];
    si.pWaitDstStageMask = &wait_stage;
    si.commandBufferCount = 1;
    si.pCommandBuffers = &cmd;
    si.signalSemaphoreCount = 1;
    si.pSignalSemaphores = &st->render_done[slot];

    VkResult sub = st->pfn_queue_submit(st->queue, 1, &si, st->in_flight[slot]);
    if (sub != VK_SUCCESS) return (int32_t)sub;

    VkPresentInfoKHR pi = {0};
    pi.sType = VK_STRUCTURE_TYPE_PRESENT_INFO_KHR;
    pi.waitSemaphoreCount = 1;
    pi.pWaitSemaphores = &st->render_done[slot];
    pi.swapchainCount = 1;
    pi.pSwapchains = &st->swapchain;
    pi.pImageIndices = &img_idx;
    VkResult pres = st->pfn_present(st->queue, &pi);
    if (pres == VK_ERROR_OUT_OF_DATE_KHR || pres == VK_SUBOPTIMAL_KHR) {
        if (st->pfn_wait_idle) st->pfn_wait_idle(st->device);
        create_swapchain_resources(st);
    }

    st->frame_slot = (slot + 1u) % MAX_FRAMES_IN_FLIGHT;
    st->frames_submitted += 1u;
    return 0;
}

int32_t hling_render_offscreen(
    void *gpu,
    const uint32_t *instances_ptr, uint64_t instances_len,
    uint32_t width, uint32_t height,
    float scale_factor,
    uint32_t bg_rgba,
    uint8_t *out_rgba_ptr, uint64_t out_rgba_len)
{
    LinuxGpuState *st = (LinuxGpuState *)gpu;
    if (!st || width == 0u || height == 0u || !out_rgba_ptr) return -1;
    uint64_t byte_len = (uint64_t)width * (uint64_t)height * 4u;
    if (out_rgba_len < byte_len) return -2;

    if (!st->device || !st->pipe_opaque || !st->pipe_alpha || !st->cmd_bufs[0] || !st->pfn_cmd_copy_img_to_buf) {
        return -3;
    }

    uint32_t inst_count = (uint32_t)(instances_len / 32u);
    if (inst_count > 0u) {
        VkDeviceSize bytes = (VkDeviceSize)instances_len * sizeof(uint32_t);
        int brc = ensure_mapped_buffer(st, &st->instance_ssbo, bytes);
        if (brc != 0) return brc;
        memcpy(st->instance_ssbo.mapped, instances_ptr, (size_t)bytes);
    }

    uint32_t color_fmt = st->swap_format ? st->swap_format : VK_FORMAT_R8G8B8A8_UNORM;
    VkImage color_img = 0, depth_img = 0;
    VkDeviceMemory color_mem = 0, depth_mem = 0, stage_mem = 0;
    VkImageView color_view = 0, depth_view = 0;
    VkBuffer stage_buf = 0;
    VkFence fence = 0;
    int32_t rc = 0;

    VkImageCreateInfo cci = {0};
    cci.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
    cci.imageType = VK_IMAGE_TYPE_2D;
    cci.format = color_fmt;
    cci.extent.width = width;
    cci.extent.height = height;
    cci.extent.depth = 1u;
    cci.mipLevels = 1u;
    cci.arrayLayers = 1u;
    cci.samples = VK_SAMPLE_COUNT_1_BIT;
    cci.tiling = VK_IMAGE_TILING_OPTIMAL;
    cci.usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
    cci.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    cci.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    if (st->pfn_create_image(st->device, &cci, NULL, &color_img) != VK_SUCCESS) { rc = -10; goto cleanup; }

    VkMemoryRequirements creq = {0};
    st->pfn_img_mem_req(st->device, color_img, &creq);
    int32_t cmt = find_memory_type(st, creq.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    if (cmt < 0) cmt = find_memory_type(st, creq.memoryTypeBits, 0);
    if (cmt < 0) { rc = -11; goto cleanup; }
    VkMemoryAllocateInfo cmai = { VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, NULL, creq.size, (uint32_t)cmt };
    if (st->pfn_alloc_mem(st->device, &cmai, NULL, &color_mem) != VK_SUCCESS) { rc = -12; goto cleanup; }
    if (st->pfn_bind_img_mem(st->device, color_img, color_mem, 0) != VK_SUCCESS) { rc = -13; goto cleanup; }

    VkImageViewCreateInfo cvci = {0};
    cvci.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
    cvci.image = color_img;
    cvci.viewType = VK_IMAGE_VIEW_TYPE_2D;
    cvci.format = color_fmt;
    cvci.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    cvci.subresourceRange.levelCount = 1u;
    cvci.subresourceRange.layerCount = 1u;
    if (st->pfn_create_view(st->device, &cvci, NULL, &color_view) != VK_SUCCESS) { rc = -14; goto cleanup; }

    VkImageCreateInfo dci = {0};
    dci.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
    dci.imageType = VK_IMAGE_TYPE_2D;
    dci.format = VK_FORMAT_D32_SFLOAT;
    dci.extent.width = width;
    dci.extent.height = height;
    dci.extent.depth = 1u;
    dci.mipLevels = 1u;
    dci.arrayLayers = 1u;
    dci.samples = VK_SAMPLE_COUNT_1_BIT;
    dci.tiling = VK_IMAGE_TILING_OPTIMAL;
    dci.usage = VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT;
    dci.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    dci.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    if (st->pfn_create_image(st->device, &dci, NULL, &depth_img) != VK_SUCCESS) { rc = -15; goto cleanup; }

    VkMemoryRequirements dreq = {0};
    st->pfn_img_mem_req(st->device, depth_img, &dreq);
    int32_t dmt = find_memory_type(st, dreq.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    if (dmt < 0) dmt = find_memory_type(st, dreq.memoryTypeBits, 0);
    if (dmt < 0) { rc = -16; goto cleanup; }
    VkMemoryAllocateInfo dmai = { VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, NULL, dreq.size, (uint32_t)dmt };
    if (st->pfn_alloc_mem(st->device, &dmai, NULL, &depth_mem) != VK_SUCCESS) { rc = -17; goto cleanup; }
    if (st->pfn_bind_img_mem(st->device, depth_img, depth_mem, 0) != VK_SUCCESS) { rc = -18; goto cleanup; }

    VkImageViewCreateInfo dvci = {0};
    dvci.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
    dvci.image = depth_img;
    dvci.viewType = VK_IMAGE_VIEW_TYPE_2D;
    dvci.format = VK_FORMAT_D32_SFLOAT;
    dvci.subresourceRange.aspectMask = VK_IMAGE_ASPECT_DEPTH_BIT;
    dvci.subresourceRange.levelCount = 1u;
    dvci.subresourceRange.layerCount = 1u;
    if (st->pfn_create_view(st->device, &dvci, NULL, &depth_view) != VK_SUCCESS) { rc = -19; goto cleanup; }

    VkBufferCreateInfo bci = {0};
    bci.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO;
    bci.size = (VkDeviceSize)byte_len;
    bci.usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT;
    bci.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    if (st->pfn_create_buffer(st->device, &bci, NULL, &stage_buf) != VK_SUCCESS) { rc = -20; goto cleanup; }

    VkMemoryRequirements breq = {0};
    st->pfn_buf_mem_req(st->device, stage_buf, &breq);
    int32_t smt = find_memory_type(st, breq.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
    if (smt < 0) { rc = -21; goto cleanup; }
    VkMemoryAllocateInfo smai = { VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, NULL, breq.size, (uint32_t)smt };
    if (st->pfn_alloc_mem(st->device, &smai, NULL, &stage_mem) != VK_SUCCESS) { rc = -22; goto cleanup; }
    if (st->pfn_bind_buf_mem(st->device, stage_buf, stage_mem, 0) != VK_SUCCESS) { rc = -23; goto cleanup; }

    VkFenceCreateInfo fci = { VK_STRUCTURE_TYPE_FENCE_CREATE_INFO, NULL, 0u };
    if (st->pfn_create_fence(st->device, &fci, NULL, &fence) != VK_SUCCESS) { rc = -24; goto cleanup; }

    if (st->pfn_wait_idle) st->pfn_wait_idle(st->device);
    VkCommandBuffer cmd = st->cmd_bufs[0];
    st->pfn_reset_cb(cmd, 0);
    VkCommandBufferBeginInfo cbbi = { VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO, NULL, VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT, NULL };
    st->pfn_begin_cb(cmd, &cbbi);

    VkExtent2D ext = { width, height };
    float logical_w = (float)width / (scale_factor > 0.25f ? scale_factor : 1.0f);
    float logical_h = (float)height / (scale_factor > 0.25f ? scale_factor : 1.0f);
    record_scene_passes(
        st, cmd,
        color_img, color_view,
        depth_img, depth_view,
        ext, color_fmt,
        instances_ptr, inst_count,
        logical_w, logical_h, scale_factor, bg_rgba);

    VkImageMemoryBarrier2 to_copy = {0};
    to_copy.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2;
    to_copy.srcStageMask = VK_PIPELINE_STAGE_2_COLOR_ATTACHMENT_OUTPUT_BIT;
    to_copy.srcAccessMask = VK_ACCESS_2_COLOR_ATTACHMENT_WRITE_BIT;
    to_copy.dstStageMask = VK_PIPELINE_STAGE_2_TRANSFER_BIT;
    to_copy.dstAccessMask = VK_ACCESS_2_TRANSFER_READ_BIT;
    to_copy.oldLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    to_copy.newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
    to_copy.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    to_copy.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    to_copy.image = color_img;
    to_copy.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    to_copy.subresourceRange.levelCount = 1u;
    to_copy.subresourceRange.layerCount = 1u;

    VkDependencyInfo copy_dep = {0};
    copy_dep.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO;
    copy_dep.imageMemoryBarrierCount = 1u;
    copy_dep.pImageMemoryBarriers = &to_copy;
    st->pfn_cmd_barrier2(cmd, &copy_dep);

    VkBufferImageCopy reg = {0};
    reg.imageSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
    reg.imageSubresource.layerCount = 1u;
    reg.imageExtent.width = width;
    reg.imageExtent.height = height;
    reg.imageExtent.depth = 1u;
    st->pfn_cmd_copy_img_to_buf(cmd, color_img, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, stage_buf, 1u, &reg);
    st->pfn_end_cb(cmd);

    VkSubmitInfo si = {0};
    si.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO;
    si.commandBufferCount = 1u;
    si.pCommandBuffers = &cmd;
    if (st->pfn_queue_submit(st->queue, 1u, &si, fence) != VK_SUCCESS) { rc = -25; goto cleanup; }
    if (st->pfn_wait_fences(st->device, 1u, &fence, VK_TRUE, ~0ULL) != VK_SUCCESS) { rc = -26; goto cleanup; }

    void *mapped = NULL;
    if (st->pfn_map_mem(st->device, stage_mem, 0, (VkDeviceSize)byte_len, 0, &mapped) != VK_SUCCESS || !mapped) {
        rc = -27;
        goto cleanup;
    }
    memcpy(out_rgba_ptr, mapped, (size_t)byte_len);
    st->pfn_unmap_mem(st->device, stage_mem);

    if (color_fmt == VK_FORMAT_B8G8R8A8_UNORM || color_fmt == VK_FORMAT_B8G8R8A8_SRGB) {
        for (uint64_t i = 0; i < byte_len; i += 4u) {
            uint8_t tmp = out_rgba_ptr[i];
            out_rgba_ptr[i] = out_rgba_ptr[i + 2u];
            out_rgba_ptr[i + 2u] = tmp;
        }
    }

cleanup:
    if (fence && st->pfn_destroy_fence) st->pfn_destroy_fence(st->device, fence, NULL);
    if (stage_buf && st->pfn_destroy_buffer) st->pfn_destroy_buffer(st->device, stage_buf, NULL);
    if (stage_mem && st->pfn_free_mem) st->pfn_free_mem(st->device, stage_mem, NULL);
    if (depth_view && st->pfn_destroy_view) st->pfn_destroy_view(st->device, depth_view, NULL);
    if (depth_img && st->pfn_destroy_image) st->pfn_destroy_image(st->device, depth_img, NULL);
    if (depth_mem && st->pfn_free_mem) st->pfn_free_mem(st->device, depth_mem, NULL);
    if (color_view && st->pfn_destroy_view) st->pfn_destroy_view(st->device, color_view, NULL);
    if (color_img && st->pfn_destroy_image) st->pfn_destroy_image(st->device, color_img, NULL);
    if (color_mem && st->pfn_free_mem) st->pfn_free_mem(st->device, color_mem, NULL);
    return rc;
}

int32_t hling_wake_pump(uint64_t wake_fd) {
    int fd = (int)(uint32_t)wake_fd;
    if (fd < 0) return -1;
    uint64_t one = 1u;
    ssize_t rc = write(fd, &one, sizeof(one));
    return (rc == (ssize_t)sizeof(one)) ? 0 : -1;
}
