CXX ?= g++
PKG_CONFIG ?= pkg-config
CXXFLAGS ?= -O2 -Wall -Wextra -std=c++17
GTK_VTE_CFLAGS := $(shell $(PKG_CONFIG) --cflags gtk+-3.0 vte-2.91)
GTK_VTE_LIBS := $(shell $(PKG_CONFIG) --libs gtk+-3.0 vte-2.91)

.PHONY: all clean

all: clientweb-app

clientweb-app: clientweb-app.cpp
	$(CXX) $(CXXFLAGS) $(GTK_VTE_CFLAGS) -o $@ $< $(GTK_VTE_LIBS) -ldl

clean:
	rm -f clientweb-app
