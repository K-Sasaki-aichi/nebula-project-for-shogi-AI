
CXX = g++

TARGET1 = bookgenerator.exe
TARGET2 = book_generator2.exe

NSHOGI_DIR := ../src/nshogi/src
NSHOGI_SRCS := $(wildcard $(NSHOGI_DIR)/core/*.cc) \
	$(wildcard $(NSHOGI_DIR)/core/internal/*.cc) \
	$(NSHOGI_DIR)/io/csa.cc

CPPFLAGS += -I$(NSHOGI_DIR)
CXXFLAGS ?= -O3 -march=native
CXXFLAGS += -std=c++20
LDFLAGS ?=

.PHONY: all clean

all: $(TARGET1)

1: $(TARGET1)

$(TARGET1): bookgenerator.cpp $(NSHOGI_SRCS)
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) $^ $(LDFLAGS) -o $@

2: $(TARGET2)

$(TARGET2): book_generator.cpp $(NSHOGI_SRCS)
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) $^ $(LDFLAGS) -o $@

clean:
	$(RM) $(TARGET1) $(TARGET2)
