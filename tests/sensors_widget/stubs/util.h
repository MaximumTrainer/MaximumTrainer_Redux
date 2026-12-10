// The suite needs real QtWidgets, so it can't take tests/intervals_icu (whose
// QApplication stub shadows the real one); reuse only its QWT-free util.h.
#include "../../intervals_icu/util.h"
