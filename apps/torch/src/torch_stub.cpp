// Simulator / desktop: no LED. Pretend it works so the UI and widget can be tried.
#include "torch.h"

namespace {
class StubBackend : public TorchBackend
{
public:
    explicit StubBackend(Torch *t) : m_torch(t) {}
    void switchOn() { m_torch->backendLit(true); }
    void switchOff() {}
private:
    Torch *m_torch;
};
}

TorchBackend *TorchBackend::create(Torch *owner) { return new StubBackend(owner); }
