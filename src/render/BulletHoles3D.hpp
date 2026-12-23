#pragma once

namespace bholes {

void add(int dim, int x, int y, int z, int face);

void captureCamera(const float* viewColMajor16, const float* projColMajor16);

void drawPreUi();
void drawOnSwap();

}
