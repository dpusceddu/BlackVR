#include "vr/quest_screen.h"

#ifdef __ANDROID__
#include <SDL3/SDL.h>
#include <vulkan/vulkan.h>

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstring>
#include <memory>
#include <string>
#include <vector>

#include "core/log.h"
#include "vr/openxr.h"
#include "vr/types.h"

namespace vr {

namespace {

constexpr uint32_t kWidth = 1280;
constexpr uint32_t kHeight = 720;

// Compact 8x8 ASCII bitmap font (32..126), 1 bit per pixel, MSB on the left.
constexpr uint8_t kFont[95][8] = {
    {0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00}, // ' '
    {0x18,0x3C,0x3C,0x18,0x18,0x00,0x18,0x00}, // '!'
    {0x36,0x36,0x00,0x00,0x00,0x00,0x00,0x00}, // '"'
    {0x36,0x36,0x7F,0x36,0x7F,0x36,0x36,0x00}, // '#'
    {0x0C,0x3E,0x03,0x1E,0x30,0x1F,0x0C,0x00}, // '$'
    {0x00,0x63,0x33,0x18,0x0C,0x66,0x63,0x00}, // '%'
    {0x1C,0x36,0x1C,0x6E,0x3B,0x33,0x6E,0x00}, // '&'
    {0x06,0x06,0x03,0x00,0x00,0x00,0x00,0x00}, // '''
    {0x18,0x0C,0x06,0x06,0x06,0x0C,0x18,0x00}, // '('
    {0x06,0x0C,0x18,0x18,0x18,0x0C,0x06,0x00}, // ')'
    {0x00,0x66,0x3C,0xFF,0x3C,0x66,0x00,0x00}, // '*'
    {0x00,0x0C,0x0C,0x3F,0x0C,0x0C,0x00,0x00}, // '+'
    {0x00,0x00,0x00,0x00,0x00,0x0C,0x0C,0x06}, // ','
    {0x00,0x00,0x00,0x3F,0x00,0x00,0x00,0x00}, // '-'
    {0x00,0x00,0x00,0x00,0x00,0x0C,0x0C,0x00}, // '.'
    {0x60,0x30,0x18,0x0C,0x06,0x03,0x01,0x00}, // '/'
    {0x3E,0x63,0x73,0x7B,0x6F,0x67,0x3E,0x00}, // '0'
    {0x0C,0x0E,0x0C,0x0C,0x0C,0x0C,0x3F,0x00}, // '1'
    {0x1E,0x33,0x30,0x1C,0x06,0x33,0x3F,0x00}, // '2'
    {0x1E,0x33,0x30,0x1C,0x30,0x33,0x1E,0x00}, // '3'
    {0x38,0x3C,0x36,0x33,0x7F,0x30,0x78,0x00}, // '4'
    {0x3F,0x03,0x1F,0x30,0x30,0x33,0x1E,0x00}, // '5'
    {0x1C,0x06,0x03,0x1F,0x33,0x33,0x1E,0x00}, // '6'
    {0x3F,0x33,0x30,0x18,0x0C,0x0C,0x0C,0x00}, // '7'
    {0x1E,0x33,0x33,0x1E,0x33,0x33,0x1E,0x00}, // '8'
    {0x1E,0x33,0x33,0x3E,0x30,0x18,0x0E,0x00}, // '9'
    {0x00,0x0C,0x0C,0x00,0x00,0x0C,0x0C,0x00}, // ':'
    {0x00,0x0C,0x0C,0x00,0x00,0x0C,0x0C,0x06}, // ';'
    {0x18,0x0C,0x06,0x03,0x06,0x0C,0x18,0x00}, // '<'
    {0x00,0x00,0x3F,0x00,0x00,0x3F,0x00,0x00}, // '='
    {0x06,0x0C,0x18,0x30,0x18,0x0C,0x06,0x00}, // '>'
    {0x1E,0x33,0x30,0x18,0x0C,0x00,0x0C,0x00}, // '?'
    {0x3E,0x63,0x7B,0x7B,0x7B,0x03,0x1E,0x00}, // '@'
    {0x0C,0x1E,0x33,0x33,0x3F,0x33,0x33,0x00}, // 'A'
    {0x3F,0x66,0x66,0x3E,0x66,0x66,0x3F,0x00}, // 'B'
    {0x3C,0x66,0x03,0x03,0x03,0x66,0x3C,0x00}, // 'C'
    {0x1F,0x36,0x66,0x66,0x66,0x36,0x1F,0x00}, // 'D'
    {0x7F,0x46,0x16,0x1E,0x16,0x46,0x7F,0x00}, // 'E'
    {0x7F,0x46,0x16,0x1E,0x16,0x06,0x0F,0x00}, // 'F'
    {0x3C,0x66,0x03,0x03,0x73,0x66,0x7C,0x00}, // 'G'
    {0x33,0x33,0x33,0x3F,0x33,0x33,0x33,0x00}, // 'H'
    {0x1E,0x0C,0x0C,0x0C,0x0C,0x0C,0x1E,0x00}, // 'I'
    {0x78,0x30,0x30,0x30,0x33,0x33,0x1E,0x00}, // 'J'
    {0x67,0x66,0x36,0x1E,0x36,0x66,0x67,0x00}, // 'K'
    {0x0F,0x06,0x06,0x06,0x46,0x66,0x7F,0x00}, // 'L'
    {0x63,0x77,0x7F,0x7F,0x6B,0x63,0x63,0x00}, // 'M'
    {0x63,0x67,0x6F,0x7B,0x73,0x63,0x63,0x00}, // 'N'
    {0x1C,0x36,0x63,0x63,0x63,0x36,0x1C,0x00}, // 'O'
    {0x3F,0x66,0x66,0x3E,0x06,0x06,0x0F,0x00}, // 'P'
    {0x1E,0x33,0x33,0x33,0x3B,0x1E,0x38,0x00}, // 'Q'
    {0x3F,0x66,0x66,0x3E,0x36,0x66,0x67,0x00}, // 'R'
    {0x1E,0x33,0x07,0x0E,0x38,0x33,0x1E,0x00}, // 'S'
    {0x3F,0x2D,0x0C,0x0C,0x0C,0x0C,0x1E,0x00}, // 'T'
    {0x33,0x33,0x33,0x33,0x33,0x33,0x3F,0x00}, // 'U'
    {0x33,0x33,0x33,0x33,0x33,0x1E,0x0C,0x00}, // 'V'
    {0x63,0x63,0x63,0x6B,0x7F,0x77,0x63,0x00}, // 'W'
    {0x63,0x63,0x36,0x1C,0x1C,0x36,0x63,0x00}, // 'X'
    {0x33,0x33,0x33,0x1E,0x0C,0x0C,0x1E,0x00}, // 'Y'
    {0x7F,0x63,0x31,0x18,0x4C,0x66,0x7F,0x00}, // 'Z'
    {0x1E,0x06,0x06,0x06,0x06,0x06,0x1E,0x00}, // '['
    {0x03,0x06,0x0C,0x18,0x30,0x60,0x40,0x00}, // '\'
    {0x1E,0x18,0x18,0x18,0x18,0x18,0x1E,0x00}, // ']'
    {0x08,0x1C,0x36,0x63,0x00,0x00,0x00,0x00}, // '^'
    {0x00,0x00,0x00,0x00,0x00,0x00,0x00,0xFF}, // '_'
    {0x0C,0x0C,0x18,0x00,0x00,0x00,0x00,0x00}, // '`'
    {0x00,0x00,0x1E,0x30,0x3E,0x33,0x6E,0x00}, // 'a'
    {0x07,0x06,0x06,0x3E,0x66,0x66,0x3B,0x00}, // 'b'
    {0x00,0x00,0x1E,0x33,0x03,0x33,0x1E,0x00}, // 'c'
    {0x38,0x30,0x30,0x3E,0x33,0x33,0x6E,0x00}, // 'd'
    {0x00,0x00,0x1E,0x33,0x3F,0x03,0x1E,0x00}, // 'e'
    {0x1C,0x36,0x06,0x0F,0x06,0x06,0x0F,0x00}, // 'f'
    {0x00,0x00,0x6E,0x33,0x33,0x3E,0x30,0x1F}, // 'g'
    {0x07,0x06,0x36,0x6E,0x66,0x66,0x67,0x00}, // 'h'
    {0x0C,0x00,0x0E,0x0C,0x0C,0x0C,0x1E,0x00}, // 'i'
    {0x30,0x00,0x30,0x30,0x30,0x33,0x33,0x1E}, // 'j'
    {0x07,0x06,0x66,0x36,0x1E,0x36,0x67,0x00}, // 'k'
    {0x0E,0x0C,0x0C,0x0C,0x0C,0x0C,0x1E,0x00}, // 'l'
    {0x00,0x00,0x33,0x7F,0x7F,0x6B,0x63,0x00}, // 'm'
    {0x00,0x00,0x1F,0x33,0x33,0x33,0x33,0x00}, // 'n'
    {0x00,0x00,0x1E,0x33,0x33,0x33,0x1E,0x00}, // 'o'
    {0x00,0x00,0x3B,0x66,0x66,0x3E,0x06,0x0F}, // 'p'
    {0x00,0x00,0x6E,0x33,0x33,0x3E,0x30,0x78}, // 'q'
    {0x00,0x00,0x3B,0x6E,0x66,0x06,0x0F,0x00}, // 'r'
    {0x00,0x00,0x3E,0x03,0x1E,0x30,0x1F,0x00}, // 's'
    {0x08,0x0C,0x3E,0x0C,0x0C,0x2C,0x18,0x00}, // 't'
    {0x00,0x00,0x33,0x33,0x33,0x33,0x6E,0x00}, // 'u'
    {0x00,0x00,0x33,0x33,0x33,0x1E,0x0C,0x00}, // 'v'
    {0x00,0x00,0x63,0x6B,0x7F,0x7F,0x36,0x00}, // 'w'
    {0x00,0x00,0x63,0x36,0x1C,0x36,0x63,0x00}, // 'x'
    {0x00,0x00,0x33,0x33,0x33,0x3E,0x30,0x1F}, // 'y'
    {0x00,0x00,0x3F,0x19,0x0C,0x26,0x3F,0x00}, // 'z'
    {0x38,0x0C,0x0C,0x07,0x0C,0x0C,0x38,0x00}, // '{'
    {0x18,0x18,0x18,0x00,0x18,0x18,0x18,0x00}, // '|'
    {0x07,0x0C,0x0C,0x38,0x0C,0x0C,0x07,0x00}, // '}'
    {0x6E,0x3B,0x00,0x00,0x00,0x00,0x00,0x00}, // '~'
};

uint32_t PackRgba(uint8_t r, uint8_t g, uint8_t b, uint8_t a = 255) {
    return uint32_t(r) | (uint32_t(g) << 8) | (uint32_t(b) << 16) | (uint32_t(a) << 24);
}

void FillRect(uint32_t* px, int x0, int y0, int w, int h, uint32_t color) {
    int x1 = std::min<int>(kWidth, x0 + w);
    int y1 = std::min<int>(kHeight, y0 + h);
    x0 = std::max(0, x0);
    y0 = std::max(0, y0);
    for (int y = y0; y < y1; y++) {
        uint32_t* row = px + size_t(y) * kWidth;
        for (int x = x0; x < x1; x++) row[x] = color;
    }
}

void DrawChar(uint32_t* px, int x, int y, int scale, char c, uint32_t color) {
    if (c < 32 || c > 126) c = '?';
    const uint8_t* glyph = kFont[c - 32];
    for (int row = 0; row < 8; row++) {
        uint8_t bits = glyph[row];
        for (int col = 0; col < 8; col++) {
            // Note: classic font8x8_basic stores bit 0 on the left.
            if (bits & (1u << col)) FillRect(px, x + col * scale, y + row * scale, scale, scale, color);
        }
    }
}

int DrawWrapped(uint32_t* px, int x, int y, int max_w, int scale, const std::string& text, uint32_t color) {
    int adv = 8 * scale;
    int line_h = 11 * scale;
    int cx = x;
    int cy = y;
    size_t i = 0;
    while (i < text.size()) {
        if (text[i] == '\n') {
            cx = x;
            cy += line_h;
            i++;
            continue;
        }
        size_t j = i;
        while (j < text.size() && text[j] != ' ' && text[j] != '\n') j++;
        int word_w = int(j - i) * adv;
        if (cx > x && cx + word_w > x + max_w) {
            cx = x;
            cy += line_h;
        }
        for (size_t k = i; k < j; k++) {
            if (cx + adv > x + max_w) {
                cx = x;
                cy += line_h;
            }
            DrawChar(px, cx, cy, scale, text[k], color);
            cx += adv;
        }
        i = j;
        if (i < text.size() && text[i] == ' ') {
            cx += adv;
            i++;
        }
    }
    return cy + line_h;
}

uint32_t FindMemType(VkPhysicalDevice phys, uint32_t bits, VkMemoryPropertyFlags want) {
    VkPhysicalDeviceMemoryProperties mp{};
    vkGetPhysicalDeviceMemoryProperties(phys, &mp);
    for (uint32_t i = 0; i < mp.memoryTypeCount; i++) {
        if ((bits & (1u << i)) && (mp.memoryTypes[i].propertyFlags & want) == want) return i;
    }
    return UINT32_MAX;
}

}  // namespace

struct QuestScreen::Impl {
    std::unique_ptr<OpenXR> xr;
    VkInstance instance = VK_NULL_HANDLE;
    VkPhysicalDevice phys = VK_NULL_HANDLE;
    VkDevice dev = VK_NULL_HANDLE;
    VkQueue queue = VK_NULL_HANDLE;
    uint32_t family = 0;
    VkCommandPool pool = VK_NULL_HANDLE;
    VkCommandBuffer cmd = VK_NULL_HANDLE;
    VkFence fence = VK_NULL_HANDLE;
    VkBuffer staging_buf = VK_NULL_HANDLE;
    VkDeviceMemory staging_mem = VK_NULL_HANDLE;
    uint32_t* mapped = nullptr;
    VkImage img = VK_NULL_HANDLE;
    VkDeviceMemory img_mem = VK_NULL_HANDLE;

    void Destroy() {
        if (dev) vkDeviceWaitIdle(dev);
        xr.reset();
        if (dev) {
            if (fence) vkDestroyFence(dev, fence, nullptr);
            if (pool) vkDestroyCommandPool(dev, pool, nullptr);
            if (img) vkDestroyImage(dev, img, nullptr);
            if (img_mem) vkFreeMemory(dev, img_mem, nullptr);
            if (staging_buf) vkDestroyBuffer(dev, staging_buf, nullptr);
            if (staging_mem) vkFreeMemory(dev, staging_mem, nullptr);
            vkDestroyDevice(dev, nullptr);
        }
        if (instance) vkDestroyInstance(instance, nullptr);
        dev = VK_NULL_HANDLE;
        instance = VK_NULL_HANDLE;
    }
};

QuestScreen::~QuestScreen() { Close(); }

bool QuestScreen::Open() {
    Close();
    auto* d = new Impl;
    d->xr = std::make_unique<OpenXR>();
    if (!d->xr->Initialize()) {
        d->Destroy();
        delete d;
        return false;
    }
    VkApplicationInfo app{VK_STRUCTURE_TYPE_APPLICATION_INFO};
    app.pApplicationName = "Black VR";
    app.apiVersion = VK_API_VERSION_1_3;
    VkInstanceCreateInfo ici{VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO};
    ici.pApplicationInfo = &app;
    if (d->xr->CreateInstance(ici, &d->instance) != VK_SUCCESS) {
        d->Destroy();
        delete d;
        return false;
    }
    d->phys = d->xr->GraphicsDevice(d->instance);
    if (!d->phys) {
        d->Destroy();
        delete d;
        return false;
    }
    uint32_t qcount = 0;
    vkGetPhysicalDeviceQueueFamilyProperties(d->phys, &qcount, nullptr);
    std::vector<VkQueueFamilyProperties> qprops(qcount);
    vkGetPhysicalDeviceQueueFamilyProperties(d->phys, &qcount, qprops.data());
    d->family = UINT32_MAX;
    for (uint32_t i = 0; i < qcount; i++) {
        if (qprops[i].queueFlags & VK_QUEUE_GRAPHICS_BIT) {
            d->family = i;
            break;
        }
    }
    if (d->family == UINT32_MAX) {
        d->Destroy();
        delete d;
        return false;
    }
    float prio = 1.0f;
    VkDeviceQueueCreateInfo qci{VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO};
    qci.queueFamilyIndex = d->family;
    qci.queueCount = 1;
    qci.pQueuePriorities = &prio;
    VkDeviceCreateInfo dci{VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO};
    dci.queueCreateInfoCount = 1;
    dci.pQueueCreateInfos = &qci;
    if (d->xr->CreateDevice(d->phys, dci, &d->dev) != VK_SUCCESS) {
        d->Destroy();
        delete d;
        return false;
    }
    vkGetDeviceQueue(d->dev, d->family, 0, &d->queue);
    if (!d->xr->Bind(d->instance, d->phys, d->dev, d->queue, d->family)) {
        d->Destroy();
        delete d;
        return false;
    }

    VkCommandPoolCreateInfo cpci{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
    cpci.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
    cpci.queueFamilyIndex = d->family;
    if (vkCreateCommandPool(d->dev, &cpci, nullptr, &d->pool) != VK_SUCCESS) {
        d->Destroy();
        delete d;
        return false;
    }
    VkCommandBufferAllocateInfo cbai{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
    cbai.commandPool = d->pool;
    cbai.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    cbai.commandBufferCount = 1;
    vkAllocateCommandBuffers(d->dev, &cbai, &d->cmd);

    VkFenceCreateInfo fci{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
    fci.flags = VK_FENCE_CREATE_SIGNALED_BIT;
    vkCreateFence(d->dev, &fci, nullptr, &d->fence);

    VkDeviceSize buf_size = VkDeviceSize(kWidth) * kHeight * 4;
    VkBufferCreateInfo bci{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
    bci.size = buf_size;
    bci.usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT;
    bci.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    if (vkCreateBuffer(d->dev, &bci, nullptr, &d->staging_buf) != VK_SUCCESS) {
        d->Destroy();
        delete d;
        return false;
    }
    VkMemoryRequirements breq{};
    vkGetBufferMemoryRequirements(d->dev, d->staging_buf, &breq);
    uint32_t btype = FindMemType(d->phys, breq.memoryTypeBits,
                                 VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
    VkMemoryAllocateInfo bai{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
    bai.allocationSize = breq.size;
    bai.memoryTypeIndex = btype;
    if (btype == UINT32_MAX || vkAllocateMemory(d->dev, &bai, nullptr, &d->staging_mem) != VK_SUCCESS ||
        vkBindBufferMemory(d->dev, d->staging_buf, d->staging_mem, 0) != VK_SUCCESS ||
        vkMapMemory(d->dev, d->staging_mem, 0, buf_size, 0, reinterpret_cast<void**>(&d->mapped)) != VK_SUCCESS) {
        d->Destroy();
        delete d;
        return false;
    }

    VkImageCreateInfo imgci{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
    imgci.imageType = VK_IMAGE_TYPE_2D;
    imgci.format = VK_FORMAT_R8G8B8A8_UNORM;
    imgci.extent = {kWidth, kHeight, 1};
    imgci.mipLevels = 1;
    imgci.arrayLayers = 1;
    imgci.samples = VK_SAMPLE_COUNT_1_BIT;
    imgci.tiling = VK_IMAGE_TILING_OPTIMAL;
    imgci.usage = VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
    imgci.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    imgci.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    if (vkCreateImage(d->dev, &imgci, nullptr, &d->img) != VK_SUCCESS) {
        d->Destroy();
        delete d;
        return false;
    }
    VkMemoryRequirements ireq{};
    vkGetImageMemoryRequirements(d->dev, d->img, &ireq);
    uint32_t itype = FindMemType(d->phys, ireq.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    VkMemoryAllocateInfo iai{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
    iai.allocationSize = ireq.size;
    iai.memoryTypeIndex = itype;
    if (itype == UINT32_MAX || vkAllocateMemory(d->dev, &iai, nullptr, &d->img_mem) != VK_SUCCESS ||
        vkBindImageMemory(d->dev, d->img, d->img_mem, 0) != VK_SUCCESS) {
        d->Destroy();
        delete d;
        return false;
    }
    impl_ = d;
    return true;
}

void QuestScreen::Close() {
    if (!impl_) return;
    impl_->Destroy();
    delete impl_;
    impl_ = nullptr;
}

bool QuestScreen::QuitRequested() const { return !impl_ || impl_->xr->QuitRequested(); }

void QuestScreen::Present(const std::string& title, const std::string& stage, const std::string& detail,
                          float fraction, const std::string& footer) {
    if (!impl_) return;
    Impl& d = *impl_;
    if (!d.xr->BeginFrame() || !d.xr->FrameOpen()) {
        SDL_Delay(16);
        return;
    }
    vkWaitForFences(d.dev, 1, &d.fence, VK_TRUE, UINT64_MAX);
    vkResetFences(d.dev, 1, &d.fence);

    // Paint the 1280x720 virtual screen.
    constexpr uint32_t kBg = 0xFF060809u;      // #090806
    constexpr uint32_t kPanel = 0xFF0E1216u;   // subtle card
    constexpr uint32_t kBorder = 0xFF34455Au;  // warm muted frame
    constexpr uint32_t kText = 0xFFD6E0E6u;    // #E6E0D6
    constexpr uint32_t kDim = 0xFF80949Eu;     // #9E9480
    constexpr uint32_t kTrack = 0xFF121A1Fu;   // #1F1A12
    constexpr uint32_t kGold = 0xFF4D94B8u;    // #B8944D
    FillRect(d.mapped, 0, 0, kWidth, kHeight, kBg);
    FillRect(d.mapped, 64, 56, kWidth - 128, kHeight - 112, kBorder);
    FillRect(d.mapped, 68, 60, kWidth - 136, kHeight - 120, kPanel);

    int x = 112;
    int max_w = kWidth - 224;
    int y = DrawWrapped(d.mapped, x, 108, max_w, 5, title, kText);
    y += 24;
    if (!stage.empty()) {
        y = DrawWrapped(d.mapped, x, y, max_w, 3, stage, kText);
        y += 18;
    }
    if (fraction >= 0.0f) {
        int bar_h = 34;
        FillRect(d.mapped, x, y, max_w, bar_h, kTrack);
        int fill_w = int(float(max_w) * std::clamp(fraction, 0.0f, 1.0f));
        if (fill_w > 0) FillRect(d.mapped, x, y, fill_w, bar_h, kGold);
        y += bar_h + 28;
    }
    if (!detail.empty()) {
        DrawWrapped(d.mapped, x, y, max_w, 3, detail, kDim);
    }
    if (!footer.empty()) {
        DrawWrapped(d.mapped, x, kHeight - 132, max_w, 2, footer, kDim);
    }

    vkResetCommandBuffer(d.cmd, 0);
    VkCommandBufferBeginInfo bi{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    vkBeginCommandBuffer(d.cmd, &bi);

    VkImageMemoryBarrier to_dst{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
    to_dst.srcQueueFamilyIndex = to_dst.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    to_dst.image = d.img;
    to_dst.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    to_dst.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    to_dst.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    to_dst.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    vkCmdPipelineBarrier(d.cmd, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0,
                         nullptr, 1, &to_dst);

    VkBufferImageCopy copy{};
    copy.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    copy.imageExtent = {kWidth, kHeight, 1};
    vkCmdCopyBufferToImage(d.cmd, d.staging_buf, d.img, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &copy);

    VkImageMemoryBarrier to_src = to_dst;
    to_src.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    to_src.newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
    to_src.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    to_src.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
    vkCmdPipelineBarrier(d.cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0,
                         nullptr, 1, &to_src);

    d.xr->CopyScreen(d.cmd, d.img, VK_FORMAT_R8G8B8A8_UNORM, kWidth, kHeight);
    vkEndCommandBuffer(d.cmd);

    VkSubmitInfo si{VK_STRUCTURE_TYPE_SUBMIT_INFO};
    si.commandBufferCount = 1;
    si.pCommandBuffers = &d.cmd;
    vkQueueSubmit(d.queue, 1, &si, d.fence);
    d.xr->EndFrame();
}

void ShowQuestMessage(const std::string& title, const std::string& body) {
    QuestScreen screen;
    if (!screen.Open()) return;
    auto start = std::chrono::steady_clock::now();
    bool armed = false;
    while (!screen.QuitRequested()) {
        SDL_Event e;
        while (SDL_PollEvent(&e)) {
            if (e.type == SDL_EVENT_QUIT) return;
        }
        screen.Present(title, {}, body, -1.0f, "Press A / B / Trigger to close.");
        auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - start);
        if (elapsed.count() > 800) {
            Tracking tr = ReadTracking();
            bool pressed = false;
            for (const auto& h : tr.hands) {
                if (h.primary || h.secondary || h.trigger > 0.7f || h.menu) pressed = true;
            }
            if (!pressed) armed = true;
            else if (armed) break;
        }
        if (elapsed.count() > 60000) break;
    }
}

}  // namespace vr
#endif
