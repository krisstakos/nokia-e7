#include "torch.h"

Torch::Torch(QObject *parent)
    : QObject(parent), m_backend(TorchBackend::create(this)), m_on(false),
      m_starting(false), m_failed(false), m_status("Off")
{
}

Torch::~Torch()
{
    delete m_backend;
}

void Torch::setOn(bool on)
{
    if (on == (m_starting || m_on))
        return;
    if (on) {
        m_starting = true;
        setFailed(false);
        setStatus("Starting…");
        m_backend->switchOn();
    } else {
        m_backend->switchOff();
        backendLit(false);
    }
}

void Torch::backendLit(bool lit)
{
    m_starting = false;
    setFailed(false);
    if (m_on != lit) {
        m_on = lit;
        emit onChanged();
    }
    setStatus(lit ? "On" : "Off");
}

void Torch::backendFailed(const QString &why)
{
    backendLit(false);
    setStatus(why);
    setFailed(true);
}

void Torch::setFailed(bool failed)
{
    if (m_failed == failed)
        return;
    m_failed = failed;
    emit failedChanged();
}

void Torch::setStatus(const QString &s)
{
    if (s == m_status)
        return;
    m_status = s;
    emit statusChanged();
}
