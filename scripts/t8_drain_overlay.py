# Overlay CP tail completion; upstream inputs remain unchanged.
def generate(root,u):
 p=root/'include/video_core/amdgpu/liverpool.h';s=(u/'src/video_core/amdgpu/liverpool.h').read_text()
 s=s.replace('        submit_done = true;','        ++cp_submit_requested;\n        submit_done = true;')
 old='        submit_cv.wait(lk, [this] { return num_submits == 0; });'
 new='''#ifdef T8_DRAIN_LEGACY_WAIT
        submit_cv.wait(lk, [this] { return num_submits == 0; });
#else
        submit_cv.wait(lk, [this] { return cp_stopped || (num_submits == 0 && num_commands == 0 && !submit_done && !cp_processing); });
#endif'''
 assert old in s;s=s.replace(old,new)
 s=s.replace('    bool IsGpuIdle() const {\n        return num_submits == 0;\n    }','''    bool IsGpuIdle() const {
        std::scoped_lock lk{submit_mutex};
        return num_submits == 0 && num_commands == 0 && !submit_done && !cp_processing;
    }
#ifdef T8_DRAIN_TEST
    void CancelAndWaitForTest() {
        SubmitDone();
        process_thread.request_stop();
        submit_cv.notify_all();
        WaitGpuIdle();
        std::unique_lock lk{submit_mutex};
        submit_cv.wait(lk,[this]{return cp_stopped;});
    }
    bool DrainEarlyForTest() const {
        std::scoped_lock lk{submit_mutex};
        return cp_processing || submit_done || num_submits != 0 || num_commands != 0;
    }
#endif''')
 s=s.replace('submit_cv.notify_one();','submit_cv.notify_all();')
 s=s.replace('    std::mutex submit_mutex;','    mutable std::mutex submit_mutex;')
 s=s.replace('    s32 curr_qid{-1};','''    s32 curr_qid{-1};
    // Completion state is protected by submit_mutex; appended to preserve prior field offsets.
    u64 cp_submit_requested{}, cp_submit_completed{};
    bool cp_processing{}, cp_stopped{};''')
 s=s.replace('u32 num_mapped_queues{1u};','std::atomic<u32> num_mapped_queues{1u};')
 p.parent.mkdir(parents=True,exist_ok=True);p.write_text(s)
 p=root/'src/video_core/amdgpu/liverpool.cpp';s=p.read_text()
 old=(u/'src/video_core/amdgpu/liverpool.cpp').read_text();a=old.index('void Liverpool::Process(std::stop_token');b=old.index('Liverpool::Task Liverpool::ProcessCeUpdate',a);old_process=old[a:b]
 new_process=old_process.replace('        }\n        if (stoken.stop_requested())', '            if (!stoken.stop_requested()) cp_processing = true;\n        }\n        if (stoken.stop_requested())',1)
 new_process=new_process.replace('                --num_submits;\n                std::scoped_lock lock2{submit_mutex};', '                std::scoped_lock lock2{submit_mutex};\n                --num_submits;')
 new_process=new_process.replace('% num_mapped_queues;', '% num_mapped_queues.load(std::memory_order_acquire);')
 a=new_process.index('        if (submit_done) {');b=new_process.index('        Platform::IrqC',a)
 new_process=new_process[:a]+'''        u64 requested{};
        {
            std::scoped_lock lk{submit_mutex};
            if (submit_done) requested = cp_submit_requested;
        }
        if (requested) {
#ifdef T8_DRAIN_TEST
            if(const char* delay=std::getenv("T8_CP_TAIL_DELAY_MS")) {
                const auto ms=std::min<unsigned long>(std::strtoul(delay,nullptr,10),2000);
                std::fprintf(stderr,"T8_CP_TAIL_BEGIN delay_ms=%lu ticket=%llu\\n",ms,(unsigned long long)requested);
                std::this_thread::sleep_for(std::chrono::milliseconds(ms));
            }
#endif
            VideoCore::EndCapture();
            if (rasterizer) {
                rasterizer->OnSubmit();
                rasterizer->Flush();
            }
            {
                std::scoped_lock lk{submit_mutex};
                cp_submit_completed = requested;
                submit_done = cp_submit_completed != cp_submit_requested;
            }
        }

'''+new_process[b:]
 new_process=new_process.replace('Signal(Platform::InterruptId::GpuIdle);','''Signal(Platform::InterruptId::GpuIdle);
        {
            std::scoped_lock lk{submit_mutex};
            cp_processing = false;
            submit_cv.notify_all();
        }''')
 pos=new_process.rfind('}');new_process=new_process[:pos]+'''    {
        std::scoped_lock lk{submit_mutex};
        cp_processing = false;
        cp_stopped = true;
        submit_cv.notify_all();
    }
'''+new_process[pos:]
 assert s.count(old_process)==2;s=s.replace(old_process,new_process)
 old_gfx='''        queue.submits.emplace(task.handle);
    }

    std::scoped_lock lk{submit_mutex};
    ++num_submits;
    submit_cv.notify_one();'''
 new_gfx='''        std::scoped_lock lk{submit_mutex};
        queue.submits.emplace(task.handle);
        ++num_submits;
        submit_cv.notify_one();
    }'''
 assert s.count(old_gfx)==2;s=s.replace(old_gfx,new_gfx)
 old_asc='''        queue.submits.emplace(task.handle);
    }

    std::scoped_lock lk{submit_mutex};
    num_mapped_queues = std::max(num_mapped_queues, gnm_vqid + 1);
    ++num_submits;
    submit_cv.notify_one();'''
 new_asc='''        std::scoped_lock lk{submit_mutex};
        queue.submits.emplace(task.handle);
        num_mapped_queues.store(std::max(num_mapped_queues.load(), gnm_vqid + 1),std::memory_order_release);
        ++num_submits;
        submit_cv.notify_one();
    }'''
 assert s.count(old_asc)==2;s=s.replace(old_asc,new_asc)
 s='#ifdef T8_DRAIN_TEST\n#include <chrono>\n#include <cstdlib>\n#include <cstdio>\n#include <thread>\n#endif\n'+s
 s=s.replace('submit_cv.notify_one();','submit_cv.notify_all();')
 s=s.replace('    process_thread.request_stop();\n    process_thread.join();','    process_thread.request_stop();\n    submit_cv.notify_all();\n    process_thread.join();')
 p.write_text(s)
