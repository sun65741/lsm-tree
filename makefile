CXX      := g++
CXXFLAGS := -std=c++17 -O2 -g -Wall -Wextra
SRCS     := test_io.cpp DB.cpp memtable.cpp WAL.cpp sstable.cpp manifest.cpp skiplist.cpp
LDFLAGS  := -lpthread

test_io: $(SRCS) $(wildcard *.h)
	$(CXX) $(CXXFLAGS) $(SRCS) -o $@ $(LDFLAGS)

run: test_io
	./test_io

clean:
	rm -f test_io