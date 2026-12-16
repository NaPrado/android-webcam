#pragma once
#include "common.h"

// Lee los frames NV12 que publica la app de Windows en la memoria compartida.
// Si no hay frames recientes, entrega una imagen de "sin senal".
class FrameReader
{
public:
    FrameReader();
    ~FrameReader();

    // Copia el frame actual (NV12, VCAM_WIDTH x VCAM_HEIGHT) en dst.
    void ReadFrame(BYTE* dst);

private:
    void TryOpen();
    void Close();
    void BuildPlaceholder();

    HANDLE _mapping = nullptr;
    BYTE* _view = nullptr;
    ULONGLONG _lastOpenAttempt = 0;
    BYTE* _placeholder = nullptr;
    BYTE* _lastGood = nullptr;
    bool _hasLastGood = false;
};
