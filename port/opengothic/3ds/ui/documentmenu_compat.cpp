#include "ui/documentmenu.h"

static bool g3dsDocShown = false;
static bool g3dsDocCloseAsked = false;

bool DocumentMenu::isShown() { return g3dsDocShown; }
void DocumentMenu::setDocumentShown(bool shown) { g3dsDocShown = shown; if(!shown) g3dsDocCloseAsked = false; }
void DocumentMenu::requestClose() { g3dsDocCloseAsked = g3dsDocShown; }
