CXX ?= g++
BUILD ?= release
TARGET ?= bookgenerator.exe

NSHOGI_DIR := ../src/nshogi
NSHOGI_OBJDIR := $(NSHOGI_DIR)/build/$(BUILD)_$(CXX)
NSHOGI_LIB := $(NSHOGI_OBJDIR)/lib/libnshogi_static.a
NSHOGI_LIB_TARGET := build/$(BUILD)_$(CXX)/lib/libnshogi_static.a

CPPFLAGS += -I$(NSHOGI_DIR)/src
CXXFLAGS ?= -O3
CXXFLAGS += -std=c++20
LDFLAGS += -L$(NSHOGI_OBJDIR)/lib
LDLIBS += -lnshogi_static

.PHONY: all clean nshogi

all: $(TARGET)

$(TARGET): bookgenerator.cpp $(NSHOGI_LIB)
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) $< -o $@ $(LDFLAGS) $(LDLIBS)

$(NSHOGI_LIB):
	$(MAKE) -C $(NSHOGI_DIR) $(NSHOGI_LIB_TARGET) \
		BUILD=$(BUILD) CXX=$(CXX)

nshogi:
	$(MAKE) -C $(NSHOGI_DIR) $(NSHOGI_LIB_TARGET) \
		BUILD=$(BUILD) CXX=$(CXX)

clean:
	$(RM) $(TARGET) bookgenerator
