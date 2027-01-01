#ifndef RECLUSE_VULKAN_SWAPCHAIN_HPP
#define RECLUSE_VULKAN_SWAPCHAIN_HPP

#pragma once

#include <Recluse/RenderApi/Swapchain.hpp>

#include "VulkanResource.hpp"
#include "VulkanCommon.hpp"

namespace Recluse {
namespace RenderApi {
namespace Vulkan {

class VulkanDevice;

class VulkanSwapchain : public Swapchain
{
public:
    VulkanSwapchain(VulkanDevice* device = nullptr, VkSurfaceKHR surface = VK_NULL_HANDLE, const Swapchain::Description& swapchainDescription = { });
    virtual ~VulkanSwapchain();

    ResultCode                  onRebuild(const Swapchain::Description& description) override;
    Resource*                   currentBackbuffer() override;
    Resource*                   backBuffer(uint idx) override;
    Swapchain::Description      getDescription() override;
    ResultCode                  setHdrMetadata(const HdrMetadata& metadata) override;
    Bool supportsHdrMetadata() const override { return isValid() && m_description.colorSpace == ColorSpace_Hdr10 && m_setHdrMetadata; }

    // Initialize the swapchain.
    ResultCode                  initialize();
    // Release the swapchain, this is essential for destroying the swaphain resources.
    void                        release();

    VkSurfaceKHR                getSurface() const { return m_surface; }

    Bool                        isValid() const override { return m_swapchain != VK_NULL_HANDLE && !m_imageResources.empty(); }
    uint                        currentImageIndex() const { return m_currentImageIndex; }
    VkResult                    acquireNextFrameIndex(VkSemaphore waitSemaphore);
    VkSemaphore                 currentSignalSemaphore() const { return m_signalSemaphores[currentImageIndex()]; }
    const Descriptor*           findResourceView(ResourceView view) const;

    VkSwapchainKHR             get() const { return m_swapchain; }

private:
    ResultCode                  initializeSwapchainResources();
    void                        destroySwapchainResources();

    VkSurfaceKHR                 m_surface;
    VkSwapchainKHR               m_swapchain;
    Swapchain::Description       m_description;
    Swapchain::Description       m_requestedDescription;
    VkDevice                     m_device;
    VkPhysicalDevice             m_physicalDevice;
    std::vector<VkSemaphore>     m_signalSemaphores;
    std::vector<VulkanResource>  m_imageResources;
    uint                         m_currentImageIndex;
    uint32_t                     m_graphicsQueueFamily;
    bool                         m_extendedColorSpaces;
    PFN_vkSetHdrMetadataEXT       m_setHdrMetadata;
    HdrMetadata                  m_hdrMetadata = {};
    bool                         m_hasHdrMetadata = false;
};
} // Vulkan
} // RenderApi
} // Recluse
#endif // RECLUSE_VULKAN_SWAPCHAIN_HPP