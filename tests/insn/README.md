# Instruction tests

These run the same instructions on the Mac's processor and in Shellix, with the same random registers, and compare the results. They need an Apple silicon Mac, `llvm-mc` from Homebrew's llvm, and a filesystem with gcc.

```
F=+v8a,+neon,+fp-armv8,+aes,+lse,+crc
python3 gen.py big $F 1 14 30           # 30 of every form of data processing instruction
MEM=1 python3 gen.py mem $F 1 6 8       # loads, stores and atomics
clang -O1 -w -o run-mac run.c
for t in big mem; do ./run-mac $t.bin 0 10000000 > $t.ref; done
python3 seq.py seq 1 60000              # sequences with branches, made out of the above
./run-mac seq.bin 0 10000000 > seq.ref
for t in big mem seq; do python3 compare.py <shellix> <fakefs> $t; done
```

The results are in `<test>.bad`. If the name of a test has `fp` in it, it also uses random rounding modes and compares the floating point exceptions. A few sequences are always different because they use a pointer as a number.
