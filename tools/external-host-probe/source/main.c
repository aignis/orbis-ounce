// SPDX-License-Identifier: MIT
#include <switch.h>
#include <vulkan/vulkan.h>
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <string.h>
#include <stdarg.h>
#include <fcntl.h>
#include <unistd.h>
#include <sys/stat.h>
#include <errno.h>
#include "bda_spirv.h"
#define STR1(x) #x
#define STR(x) STR1(x)
#ifndef PROBE_BUILD_ID
#define PROBE_BUILD_ID unversioned
#endif
static FILE *logfile;
static void debug_error(const char *operation, long code) {
    char text[256];
    int n=snprintf(text,sizeof(text),"external-host-probe %s error=%ld\n",operation,code);
    if(n>0) svcOutputDebugString(text,strnlen(text,sizeof(text)));
}
static void record(const char *fmt, ...) {
    char text[1024];
    va_list a, copy; va_start(a,fmt); va_copy(copy,a);
    int n=vsnprintf(text,sizeof(text),fmt,copy); va_end(copy);
    if(n>0) svcOutputDebugString(text,strnlen(text,sizeof(text)));
    if(vfprintf(logfile,fmt,a)<0) debug_error("log.write",errno);
    va_end(a);
    if(fflush(logfile)!=0) debug_error("log.flush",errno);
    if(fsync(fileno(logfile))!=0) debug_error("log.fsync",errno);
}
#define CHECK(x) do { VkResult r=(x); record("%s result=%d\n",#x,r); if(r!=VK_SUCCESS) goto done; } while(0)

// Keep every successful allocation live until the caller finishes its phase.
static VkResult ladder(VkDevice device, const char *phase, VkDeviceMemory **blocks,
                       size_t *count) {
    *blocks=NULL; *count=0;
    size_t capacity=0;
    VkMemoryAllocateInfo ai={.sType=VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO,
        .allocationSize=64ull*1024*1024,.memoryTypeIndex=0};
    for(;;) {
        if(*count==capacity) {
            size_t next=capacity?capacity*2:128;
            void *grown=realloc(*blocks,next*sizeof(**blocks));
            if(!grown) {record("%s metadata_allocation_failed blocks=%zu\n",phase,*count);return VK_ERROR_OUT_OF_HOST_MEMORY;}
            *blocks=grown; capacity=next;
        }
        VkResult r=vkAllocateMemory(device,&ai,NULL,&(*blocks)[*count]);
        record("%s vkAllocateMemory type=0 block_mib=64 index=%zu VkResult=%d\n",phase,*count,r);
        if(r!=VK_SUCCESS) {
            record("%s blocks=%zu %s_mib=%llu first_failure=%d\n",phase,*count,phase,(unsigned long long)*count*64,r);
            return r;
        }
        ++*count;
    }
}
static void release_blocks(VkDevice device, VkDeviceMemory **blocks, size_t *count) {
    for(size_t i=0;i<*count;i++) vkFreeMemory(device,(*blocks)[i],NULL);
    free(*blocks); *blocks=NULL; *count=0;
}

static int run(void) {
    int pass=0, submitted=0, phase_b_started=0;
    uint64_t phase_a_mib=0, phase_b_mib=0;
    VkDeviceMemory *blocks=NULL; size_t block_count=0;
    VkInstance instance=VK_NULL_HANDLE; VkDevice device=VK_NULL_HANDLE;
    VkBuffer buffer=VK_NULL_HANDLE; VkDeviceMemory memory=VK_NULL_HANDLE;
    VkCommandPool pool=VK_NULL_HANDLE; VkFence fence=VK_NULL_HANDLE;
    VkShaderModule shader=VK_NULL_HANDLE;
    VkPipelineLayout layout=VK_NULL_HANDLE;
    VkPipeline pipeline=VK_NULL_HANDLE;
    void *arena=NULL, *mapped=NULL;
    const VkDeviceSize size=3584ull*1024*1024;
    const VkDeviceSize offsets[]={0,3500ull*1024*1024};
    const VkDeviceSize sample_size=4096;
    VkApplicationInfo app={.sType=VK_STRUCTURE_TYPE_APPLICATION_INFO,.pApplicationName="external-host-probe",.apiVersion=VK_API_VERSION_1_1};
    VkInstanceCreateInfo ici={.sType=VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO,.pApplicationInfo=&app};
    CHECK(vkCreateInstance(&ici,NULL,&instance));
    VkPhysicalDevice physical[8]; uint32_t count=8;
    CHECK(vkEnumeratePhysicalDevices(instance,&count,physical));
    if(!count) {record("no_physical_devices\n");goto done;}
    VkPhysicalDevice gpu=physical[0];
    VkExtensionProperties extensions[256]; count=256;
    CHECK(vkEnumerateDeviceExtensionProperties(gpu,NULL,&count,extensions));
    int bda_extension=0;
    for(uint32_t i=0;i<count;i++) if(!strcmp(extensions[i].extensionName,VK_KHR_BUFFER_DEVICE_ADDRESS_EXTENSION_NAME)) bda_extension=1;
    int supported=0; for(uint32_t i=0;i<count;i++) if(!strcmp(extensions[i].extensionName,VK_EXT_EXTERNAL_MEMORY_HOST_EXTENSION_NAME)) supported=1;
    record("VK_EXT_external_memory_host supported=%d\n",supported);
    if(!supported) goto done;
    VkPhysicalDeviceExternalMemoryHostPropertiesEXT hp={.sType=VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_EXTERNAL_MEMORY_HOST_PROPERTIES_EXT};
    VkPhysicalDeviceMaintenance4Properties maintenance={.sType=VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_MAINTENANCE_4_PROPERTIES};
    hp.pNext=&maintenance;
    VkPhysicalDeviceProperties2 props={.sType=VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2,.pNext=&hp};
    vkGetPhysicalDeviceProperties2(gpu,&props);
    record("device=%s driverVersion=%u minImportedHostPointerAlignment=%llu\n",props.properties.deviceName,props.properties.driverVersion,(unsigned long long)hp.minImportedHostPointerAlignment);
    int maintenance_supported=0;
    for(uint32_t i=0;i<count;i++) if(!strcmp(extensions[i].extensionName,VK_KHR_MAINTENANCE_4_EXTENSION_NAME)) maintenance_supported=1;
    record("maxBufferSize=%llu maintenance4_supported=%d nonCoherentAtomSize=%llu\n",(unsigned long long)maintenance.maxBufferSize,maintenance_supported,(unsigned long long)props.properties.limits.nonCoherentAtomSize);
    VkPhysicalDeviceMemoryProperties mp; vkGetPhysicalDeviceMemoryProperties(gpu,&mp);
    for(uint32_t i=0;i<mp.memoryTypeCount;i++) record("memoryType=%u flags=0x%x heap=%u\n",i,mp.memoryTypes[i].propertyFlags,mp.memoryTypes[i].heapIndex);
    if(!mp.memoryTypeCount || !(mp.memoryTypes[0].propertyFlags&VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT)) {record("type0_not_DeviceLocal\n");goto done;}
    VkQueueFamilyProperties families[64]; count=64; vkGetPhysicalDeviceQueueFamilyProperties(gpu,&count,families);
    uint32_t family=UINT32_MAX; for(uint32_t i=0;i<count;i++) if(families[i].queueCount && (families[i].queueFlags&VK_QUEUE_COMPUTE_BIT)) {family=i;break;}
    if(family==UINT32_MAX) {record("no_compute_queue\n");goto done;}
    float priority=1; VkDeviceQueueCreateInfo qi={.sType=VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO,.queueFamilyIndex=family,.queueCount=1,.pQueuePriorities=&priority};
    const char *ext[]={VK_EXT_EXTERNAL_MEMORY_HOST_EXTENSION_NAME,VK_KHR_BUFFER_DEVICE_ADDRESS_EXTENSION_NAME};
    VkPhysicalDeviceBufferDeviceAddressFeatures bda={.sType=VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_BUFFER_DEVICE_ADDRESS_FEATURES};
    VkPhysicalDeviceFeatures2 features={.sType=VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2,.pNext=&bda};
    vkGetPhysicalDeviceFeatures2(gpu,&features);
    record("bufferDeviceAddress supported=%u extension=%d\n",bda.bufferDeviceAddress,bda_extension);
    bda.bufferDeviceAddressCaptureReplay=VK_FALSE;
    bda.bufferDeviceAddressMultiDevice=VK_FALSE;
    VkDeviceCreateInfo di={.sType=VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO,.queueCreateInfoCount=1,.pQueueCreateInfos=&qi,.pNext=bda_extension?&bda:NULL,.enabledExtensionCount=bda_extension?2:1,.ppEnabledExtensionNames=ext};
    CHECK(vkCreateDevice(gpu,&di,NULL,&device));
    VkQueue queue; vkGetDeviceQueue(device,family,0,&queue);
    if(!bda_extension || !bda.bufferDeviceAddress) {record("BufferCache test unavailable: bufferDeviceAddress feature missing\n");goto done;}
    const VkBufferUsageFlags usage=VK_BUFFER_USAGE_VERTEX_BUFFER_BIT|VK_BUFFER_USAGE_INDEX_BUFFER_BIT|VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT|VK_BUFFER_USAGE_STORAGE_BUFFER_BIT|VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT|VK_BUFFER_USAGE_TRANSFER_SRC_BIT|VK_BUFFER_USAGE_TRANSFER_DST_BIT|VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT;
    record("BufferCache usage=0x%x size=%llu\n",usage,(unsigned long long)size);
    VkPhysicalDeviceExternalBufferInfo eb={.sType=VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_EXTERNAL_BUFFER_INFO,.usage=usage,.handleType=VK_EXTERNAL_MEMORY_HANDLE_TYPE_HOST_ALLOCATION_BIT_EXT};
    VkExternalBufferProperties ep={.sType=VK_STRUCTURE_TYPE_EXTERNAL_BUFFER_PROPERTIES}; vkGetPhysicalDeviceExternalBufferProperties(gpu,&eb,&ep);
    record("externalMemoryFeatures=0x%x compatibleHandleTypes=0x%x\n",ep.externalMemoryProperties.externalMemoryFeatures,ep.externalMemoryProperties.compatibleHandleTypes);
    if(!(ep.externalMemoryProperties.externalMemoryFeatures&VK_EXTERNAL_MEMORY_FEATURE_IMPORTABLE_BIT)) goto done;
    VkExternalMemoryBufferCreateInfo be={.sType=VK_STRUCTURE_TYPE_EXTERNAL_MEMORY_BUFFER_CREATE_INFO,.handleTypes=VK_EXTERNAL_MEMORY_HANDLE_TYPE_HOST_ALLOCATION_BIT_EXT};
    VkBufferCreateInfo bi={.sType=VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO,.pNext=&be,.size=size,.usage=usage,.sharingMode=VK_SHARING_MODE_EXCLUSIVE};
    CHECK(vkCreateBuffer(device,&bi,NULL,&buffer));
    VkMemoryRequirements req; vkGetBufferMemoryRequirements(device,buffer,&req);
    VkDeviceSize alignment=hp.minImportedHostPointerAlignment;
    if(alignment<req.alignment) alignment=req.alignment;
    if(alignment<sizeof(void*)) alignment=sizeof(void*);
    VkDeviceSize bytes=(req.size+alignment-1)/alignment*alignment;
    record("requested=%llu allocationSize=%llu alignment=%llu source=aligned_heap_standin_guest_arena\n",(unsigned long long)size,(unsigned long long)bytes,(unsigned long long)alignment);
    if(!alignment || (alignment&(alignment-1)) || posix_memalign(&arena,(size_t)alignment,(size_t)bytes)) {record("heap_allocation_failed\n");goto done;}
    // Commit physical host RAM before measuring either Vulkan ladder.
    record("host_touch_begin bytes=%llu page_size=4096\n",(unsigned long long)bytes);
    volatile unsigned char *pages=arena;
    for(VkDeviceSize i=0;i<bytes;i+=4096) pages[i]=0x5a;
    record("host_touched bytes=%llu page_size=4096 pages=%llu\n",(unsigned long long)bytes,(unsigned long long)((bytes+4095)/4096));
    VkShaderModuleCreateInfo sci={.sType=VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO,.codeSize=sizeof(bda_spirv),.pCode=bda_spirv};
    CHECK(vkCreateShaderModule(device,&sci,NULL,&shader));
    VkPushConstantRange push={.stageFlags=VK_SHADER_STAGE_COMPUTE_BIT,.offset=0,.size=sizeof(VkDeviceAddress)};
    VkPipelineLayoutCreateInfo lci={.sType=VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO,.pushConstantRangeCount=1,.pPushConstantRanges=&push};
    CHECK(vkCreatePipelineLayout(device,&lci,NULL,&layout));
    VkComputePipelineCreateInfo cpi={.sType=VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO,.stage={.sType=VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,.stage=VK_SHADER_STAGE_COMPUTE_BIT,.module=shader,.pName="main"},.layout=layout};
    CHECK(vkCreateComputePipelines(device,VK_NULL_HANDLE,1,&cpi,NULL,&pipeline));
    VkCommandPoolCreateInfo pci={.sType=VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO,.queueFamilyIndex=family}; CHECK(vkCreateCommandPool(device,&pci,NULL,&pool));
    VkCommandBufferAllocateInfo ca={.sType=VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO,.commandPool=pool,.level=VK_COMMAND_BUFFER_LEVEL_PRIMARY,.commandBufferCount=1};
    VkCommandBuffer cmd; CHECK(vkAllocateCommandBuffers(device,&ca,&cmd));
    VkResult failure_a=ladder(device,"phase_a",&blocks,&block_count);
    phase_a_mib=(uint64_t)block_count*64;
    release_blocks(device,&blocks,&block_count);
    record("phase_a_released phase_a_mib=%llu VkResult=%d\n",(unsigned long long)phase_a_mib,failure_a);
    if(failure_a==VK_ERROR_DEVICE_LOST) goto done;
    PFN_vkGetMemoryHostPointerPropertiesEXT query=(PFN_vkGetMemoryHostPointerPropertiesEXT)vkGetDeviceProcAddr(device,"vkGetMemoryHostPointerPropertiesEXT");
    if(!query) {record("vkGetMemoryHostPointerPropertiesEXT unavailable\n");goto done;}
    VkMemoryHostPointerPropertiesEXT ptr={.sType=VK_STRUCTURE_TYPE_MEMORY_HOST_POINTER_PROPERTIES_EXT};
    record("vkGetMemoryHostPointerPropertiesEXT pointer=%p\n",arena);
    CHECK(query(device,VK_EXTERNAL_MEMORY_HANDLE_TYPE_HOST_ALLOCATION_BIT_EXT,arena,&ptr));
    uint32_t bits=ptr.memoryTypeBits & req.memoryTypeBits;
    record("hostPointerMemoryTypeBits=0x%x bufferMemoryTypeBits=0x%x intersection=0x%x\n",ptr.memoryTypeBits,req.memoryTypeBits,bits);
    uint32_t type=UINT32_MAX;
    for(uint32_t i=0;i<mp.memoryTypeCount;i++) if((bits&(1u<<i)) && (mp.memoryTypes[i].propertyFlags&VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT)) {type=i;if(mp.memoryTypes[i].propertyFlags&VK_MEMORY_PROPERTY_HOST_COHERENT_BIT) break;}
    if(type==UINT32_MAX) {record("no_host_visible_type\n");goto done;}
    int coherent=!!(mp.memoryTypes[type].propertyFlags&VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
    VkMemoryDedicatedAllocateInfo dedicated={.sType=VK_STRUCTURE_TYPE_MEMORY_DEDICATED_ALLOCATE_INFO,.buffer=buffer};
    VkMemoryAllocateFlagsInfo flags={.sType=VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_FLAGS_INFO,.pNext=&dedicated,.flags=VK_MEMORY_ALLOCATE_DEVICE_ADDRESS_BIT};
    VkImportMemoryHostPointerInfoEXT imp={.sType=VK_STRUCTURE_TYPE_IMPORT_MEMORY_HOST_POINTER_INFO_EXT,.pNext=&flags,.handleType=VK_EXTERNAL_MEMORY_HANDLE_TYPE_HOST_ALLOCATION_BIT_EXT,.pHostPointer=arena};
    VkMemoryAllocateInfo ai={.sType=VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO,.pNext=&imp,.allocationSize=bytes,.memoryTypeIndex=type};
    CHECK(vkAllocateMemory(device,&ai,NULL,&memory));
    CHECK(vkBindBufferMemory(device,buffer,memory,0));
    PFN_vkGetBufferDeviceAddressKHR address_fn=(PFN_vkGetBufferDeviceAddressKHR)vkGetDeviceProcAddr(device,"vkGetBufferDeviceAddressKHR");
    if(!address_fn) {record("vkGetBufferDeviceAddressKHR unavailable\n");goto done;}
    VkBufferDeviceAddressInfo address_info={.sType=VK_STRUCTURE_TYPE_BUFFER_DEVICE_ADDRESS_INFO,.buffer=buffer};
    VkDeviceAddress address=address_fn(device,&address_info);
    record("vkGetBufferDeviceAddress GPU_VA=0x%llx non_null=%d\n",(unsigned long long)address,address!=0);
    if(!address) goto done;
    CHECK(vkMapMemory(device,memory,0,VK_WHOLE_SIZE,0,&mapped));
    phase_b_started=1;
    VkResult failure_b=ladder(device,"phase_b",&blocks,&block_count);
    phase_b_mib=(uint64_t)block_count*64;
    record("coexistence phase_a_mib=%llu phase_b_mib=%llu delta_mib=%lld VkResult=%d imported_live=1\n",(unsigned long long)phase_a_mib,(unsigned long long)phase_b_mib,(long long)phase_b_mib-(long long)phase_a_mib,failure_b);
    if(failure_b==VK_ERROR_DEVICE_LOST) goto done;
    // Only touch/flush the two samples; all type-0 allocations remain live.
    for(unsigned sample=0;sample<2;sample++) {
        uint32_t *initial=(uint32_t*)((unsigned char*)arena+offsets[sample]);
        for(uint32_t i=0;i<sample_size/4;i++) initial[i]=(i*1664525u)^0x13579bdfu;
    }
    VkMappedMemoryRange ranges[2];
    VkDeviceSize atom=props.properties.limits.nonCoherentAtomSize;
    for(unsigned sample=0;sample<2;sample++) {
        VkDeviceSize start=offsets[sample]/atom*atom;
        VkDeviceSize end=(offsets[sample]+sample_size+atom-1)/atom*atom;
        ranges[sample]=(VkMappedMemoryRange){.sType=VK_STRUCTURE_TYPE_MAPPED_MEMORY_RANGE,.memory=memory,.offset=start,.size=end-start};
    }
    CHECK(vkFlushMappedMemoryRanges(device,2,ranges));
    record("BDA_shader_roundtrip begin samples=2 bytes_each=4096 type0_blocks_live=%zu coherent=%d\n",block_count,coherent);
    VkCommandBufferBeginInfo begin={.sType=VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO}; CHECK(vkBeginCommandBuffer(cmd,&begin));
    VkMemoryBarrier host_ready={.sType=VK_STRUCTURE_TYPE_MEMORY_BARRIER,.srcAccessMask=VK_ACCESS_HOST_WRITE_BIT,.dstAccessMask=VK_ACCESS_SHADER_READ_BIT|VK_ACCESS_SHADER_WRITE_BIT};
    vkCmdPipelineBarrier(cmd,VK_PIPELINE_STAGE_HOST_BIT,VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,0,1,&host_ready,0,NULL,0,NULL);
    vkCmdBindPipeline(cmd,VK_PIPELINE_BIND_POINT_COMPUTE,pipeline);
    for(unsigned sample=0;sample<2;sample++) {
        VkDeviceAddress sample_address=address+offsets[sample];
        vkCmdPushConstants(cmd,layout,VK_SHADER_STAGE_COMPUTE_BIT,0,sizeof(sample_address),&sample_address);
        vkCmdDispatch(cmd,16,1,1);
    }
    VkBufferMemoryBarrier barrier={.sType=VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER,.srcAccessMask=VK_ACCESS_SHADER_WRITE_BIT,.dstAccessMask=VK_ACCESS_HOST_READ_BIT,.srcQueueFamilyIndex=VK_QUEUE_FAMILY_IGNORED,.dstQueueFamilyIndex=VK_QUEUE_FAMILY_IGNORED,.buffer=buffer,.offset=0,.size=size};
    vkCmdPipelineBarrier(cmd,VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,VK_PIPELINE_STAGE_HOST_BIT,0,0,NULL,1,&barrier,0,NULL);
    CHECK(vkEndCommandBuffer(cmd));
    VkFenceCreateInfo fi={.sType=VK_STRUCTURE_TYPE_FENCE_CREATE_INFO}; CHECK(vkCreateFence(device,&fi,NULL,&fence));
    VkSubmitInfo si={.sType=VK_STRUCTURE_TYPE_SUBMIT_INFO,.commandBufferCount=1,.pCommandBuffers=&cmd};
    CHECK(vkQueueSubmit(queue,1,&si,fence)); submitted=1;
    CHECK(vkWaitForFences(device,1,&fence,VK_TRUE,30000000000ull));
    submitted=0; // Fence completion permits resource destruction without an idle wait.
    CHECK(vkInvalidateMappedMemoryRanges(device,2,ranges));
    pass=1;
    for(unsigned sample=0;sample<2;sample++) {
        uint64_t bad=0,first=UINT64_MAX;
        const volatile unsigned char *cpu=(unsigned char*)arena+offsets[sample];
        for(uint64_t i=0;i<sample_size;i++) {
            uint32_t word=(uint32_t)(i/4);
            uint32_t pattern=(((word*1664525u)^0x13579bdfu)^0xa5a5a5a5u)+word;
            unsigned char expected=(pattern>>((i%4)*8))&255;
            if(cpu[i]!=expected) {if(!bad) first=i;bad++;}
        }
        record("BDA_shader_roundtrip offset=%llu bytes=4096 mismatches=%llu first=%llu type0_blocks_live=%zu\n",(unsigned long long)offsets[sample],(unsigned long long)bad,(unsigned long long)first,block_count);
        if(bad) pass=0;
    }

done:
    if(device) {
        if(submitted) {
            // A timed out or failed fence can leave live GPU work. Do not wait again
            // or destroy its resources; process exit reclaims them.
            record("cleanup_skipped_gpu_work_unconfirmed; exiting without vkDeviceWaitIdle\n");
            return 1;
        }
        if(phase_b_started) {
            VkResult alive=vkDeviceWaitIdle(device);
            record("phase_b vkDeviceWaitIdle VkResult=%d device_alive=%d\n",alive,alive==VK_SUCCESS);
            if(alive!=VK_SUCCESS) pass=0;
        }
        release_blocks(device,&blocks,&block_count);
        if(pipeline) vkDestroyPipeline(device,pipeline,NULL);
        if(layout) vkDestroyPipelineLayout(device,layout,NULL);
        if(shader) vkDestroyShaderModule(device,shader,NULL);
        if(mapped) vkUnmapMemory(device,memory);
        if(fence) vkDestroyFence(device,fence,NULL);
        if(pool) vkDestroyCommandPool(device,pool,NULL);
        if(buffer) vkDestroyBuffer(device,buffer,NULL);
        if(memory) vkFreeMemory(device,memory,NULL);
        free(arena); arena=NULL;
        vkDestroyDevice(device,NULL);
    }
    record("RESULT pass=%d phase_a_mib=%llu phase_b_mib=%llu delta_mib=%lld\n",pass,(unsigned long long)phase_a_mib,(unsigned long long)phase_b_mib,(long long)phase_b_mib-(long long)phase_a_mib);
    free(arena); if(instance) vkDestroyInstance(instance,NULL);
    return pass?0:1;
}
static int open_run_log(char *path, size_t capacity) {
    if(mkdir("sdmc:/me1",0777)!=0 && errno!=EEXIST) {
        debug_error("mkdir.me1",errno); return -1;
    }
    if(mkdir("sdmc:/me1/probes",0777)!=0 && errno!=EEXIST) {
        debug_error("mkdir.probes",errno); return -1;
    }
    for(unsigned i=0;i<100000;i++) {
        char directory[128];
        snprintf(directory,sizeof(directory),"sdmc:/me1/probes/external-host-run-%05u",i);
        if(mkdir(directory,0777)==0) {
            snprintf(path,capacity,"%s/probe.log",directory);
            int fd=open(path,O_WRONLY|O_CREAT|O_EXCL,0666);
            if(fd<0) debug_error("open.probe.log",errno);
            return fd;
        }
        if(errno!=EEXIST) {debug_error("mkdir.run",errno);return -1;}
    }
    debug_error("run_directories_exhausted",100000);
    return -1;
}
int main(void) {
    Result rc=smInitialize();
    if(R_FAILED(rc)) {debug_error("smInitialize",rc);return 2;}
    // libounce normally mounts sdmc before main. Try it before mounting again.
    char path[160];
    int mounted_here=0;
    int fd=open_run_log(path,sizeof(path));
    if(fd<0) {
        rc=fsdevMountSdmc();
        debug_error("fallback.fsdevMountSdmc.result",rc);
        mounted_here=R_SUCCEEDED(rc);
        fd=open_run_log(path,sizeof(path));
    }
    if(fd<0) {
        debug_error("exit.log_open_failed",2);
        if(mounted_here) fsdevUnmountDevice("sdmc");
        smExit();return 2;
    }
    logfile=fdopen(fd,"w");
    if(!logfile) {
        debug_error("fdopen",errno);
        if(close(fd)!=0) debug_error("close",errno);
        if(mounted_here) fsdevUnmountDevice("sdmc");
        smExit();return 2;
    }
    record("external-host-probe T350 build=" STR(PROBE_BUILD_ID) " %s %s run=%s\n",__DATE__,__TIME__,path);
    int result=run();
    record("exit result=%d\n",result);
    if(fclose(logfile)!=0) debug_error("log.close",errno);
    if(mounted_here) fsdevUnmountDevice("sdmc");
    smExit();return result;
}
