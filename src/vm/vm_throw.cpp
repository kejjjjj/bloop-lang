#include "vm/vm.hpp"
#include "vm/value.hpp"
#include "vm/heap/dvalue.hpp"
#include "vm/exception.hpp"
#include "utils/fmt.hpp"
#include "vm/frame.hpp"

using namespace bloop::vm;

void VM::Throw(Value value) {
    //assert(!m_oStack.empty() && "Throw called with empty stack");

    // inside VM::Call, only the frames of the callee may handle the exception
    while (m_oFrames.size() > m_uThrowBoundary) {
        auto& frame = m_pCurrentFrame;
        assert(frame != nullptr && "Current frame pointer is null while frames exist");
        assert(frame == &m_oFrames.back() && "m_pCurrentFrame does not point to top of frame stack");

        [[maybe_unused]] const auto& bytecode = m_refMetaData.m_oVMData.m_oChunks[frame->m_pChunk->m_uMetadata].m_oByteCode;

        assert(frame->m_uBase <= m_oStack.size() && "Frame base is beyond current stack size");
        assert(frame->m_pChunk != nullptr && "Frame has no chunk");
        assert(frame->m_pIp <= bytecode.data() + bytecode.size() && "IP out of bounds in chunk");

        if (!frame->m_oExceptionHandlers.empty()) {
            const auto& top = frame->m_oExceptionHandlers.back();

            assert(top.m_uBase <= m_oStack.size() && "TRY base is beyond current stack size");
            assert(top.m_uBase >= frame->m_uBase && "TRY base is below current frame base");
            assert(top.m_uCatchVar < 1000 && "Catch variable index looks unreasonably large"); // arbitrary reasonable limit
            assert(top.m_uIp < bytecode.size() && "Catch IP is out of bounds");

            assert(m_oStack.size() >= top.m_uBase && "Stack size already smaller than TRY base");


            m_oStack.resize(top.m_uBase);

#if defined(DEBUG) || defined(_DEBUG)
            m_oGC.CheckUpValueList();
#endif

            assert(m_oStack.size() == top.m_uBase && "Stack resize did not set expected size");
            assert(frame->m_uBase <= m_oStack.size() && "Frame base now invalid after resize");

            const auto catch_slot = frame->m_uBase + top.m_uCatchVar;
            assert(catch_slot >= frame->m_uBase && "Catch slot below frame base");

            if (frame->m_eChunkType == CallFrame::ChunkType::ct_chunk) {
                if (catch_slot >= m_oGlobals.size())
                    ThrowError(BLOOPTEXT("catch variable global slot out of bounds"));
                m_oGlobals[catch_slot] = value;
            } else {
                if (catch_slot >= m_oStack.size())
                    ThrowError(BLOOPTEXT("catch variable stack slot out of bounds"));
                m_oStack[catch_slot] = value;
            }

            frame->m_pIp = frame->m_pIpBase + top.m_uIp;
            assert(frame->m_pIp < bytecode.data() + bytecode.size() && "Restored IP out of bounds");

            frame->m_oExceptionHandlers.pop_back();
            m_oUnwound.clear(); // (caught: whatever it left behind isn't an error's trace)

            assert(!frame->m_oExceptionHandlers.empty() || frame->m_oExceptionHandlers.size() == 0);
            return; 
        }

        // where it was in this call, for the error's trace if nothing catches it
        m_oUnwound.push_back(frame->GetCurrentPosition(*this));

        assert(frame->m_uBase <= m_oStack.size() && "Frame base exceeds stack size before close");
        m_oGC.CloseUpValues(m_oStack.data() + frame->m_uBase);
        PopFrame();

        if (!m_oFrames.empty()) {
            assert(m_pCurrentFrame == &m_oFrames.back() && "Current frame not updated after PopFrame");
            assert(m_pCurrentFrame->m_uBase <= m_oStack.size() && "New frame base exceeds stack after pop");
        } else {
            assert(m_pCurrentFrame == nullptr && "Current frame not cleared after last pop");
        }
    }

    // nothing in the coroutine caught it: the coroutine ends, and the exception goes on where it was resumed
    if (m_bCoroutineBoundary) {
        m_oTransfer = value;
        throw exception::CoroutineUnwind{};
    }

    if (m_uThrowBoundary)
        throw exception::VMError(bloop::fmt::format(BLOOPTEXT("uncaught exception in a function called by a native function: {}"), value.ValueToString()));

    throw exception::VMError(bloop::fmt::format(BLOOPTEXT("uncaught exception: {}"), value.ValueToString()));
}