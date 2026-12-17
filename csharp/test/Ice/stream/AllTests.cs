// Copyright (c) ZeroC, Inc.

using System.Collections;
using System.Diagnostics;

namespace Ice.stream;

public class AllTests : global::Test.AllTests
{
    //
    // There does not appear to be any way to compare collections
    // in either C# or with the .NET framework. Something like
    // C++ STL EqualRange would be nice...
    //
    private static bool Compare(ICollection c1, ICollection c2)
    {
        if (c1 == null)
        {
            return c2 == null;
        }
        if (c2 == null)
        {
            return false;
        }
        if (!c1.GetType().Equals(c2.GetType()))
        {
            return false;
        }

        if (c1.Count != c2.Count)
        {
            return false;
        }

        IEnumerator i1 = c1.GetEnumerator();
        IEnumerator i2 = c2.GetEnumerator();
        while (i1.MoveNext())
        {
            i2.MoveNext();
            if (i1.Current is ICollection)
            {
                Debug.Assert(i2.Current is ICollection);
                if (!Compare((ICollection)i1.Current, (ICollection)i2.Current))
                {
                    return false;
                }
            }
            else if (!i1.Current.Equals(i2.Current))
            {
                return false;
            }
        }
        return true;
    }

    public class CustomSliceLoader : Ice.SliceLoader
    {
        internal bool useReader { get; set; }

        public object newInstance(string typeId)
        {
            if (typeId == Test.MyClass.ice_staticId())
            {
                if (useReader)
                {
                    return new TestValueReader();
                }
                else
                {
                    return new Test.MyClass();
                }
            }
            return null;
        }
    }

    private class TestValueWriter : Ice.Value
    {
        public TestValueWriter(Test.MyClass obj) => this.obj = obj;

        public override void iceRead(Ice.InputStream inS) => Debug.Assert(false);

        public override void iceWrite(Ice.OutputStream outS)
        {
            obj.iceWrite(outS);
            called = true;
        }

        internal Test.MyClass obj;
        internal bool called;
    }

    private class TestValueReader : Ice.Value
    {
        public override void iceRead(Ice.InputStream inS)
        {
            obj = new Test.MyClass();
            obj.iceRead(inS);
            called = true;
        }

        public override void iceWrite(Ice.OutputStream outS) => Debug.Assert(false);

        internal Test.MyClass obj;
        internal bool called;
    }

    private class TestReadValueCallback
    {
        public void invoke(Ice.Value obj) => this.obj = obj;

        internal Ice.Value obj;
    }

    public static int allTests(global::Test.TestHelper helper, CustomSliceLoader customSliceLoader)
    {
        Communicator communicator = helper.communicator();

        Ice.InputStream inS;
        Ice.OutputStream outS;

        TextWriter output = helper.getWriter();
        output.Write("testing primitive types... ");
        output.Flush();
        {
            byte[] data = [];
            inS = new Ice.InputStream(communicator, data);
        }

        {
            outS = new Ice.OutputStream(communicator);
            outS.startEncapsulation();
            outS.writeBool(true);
            outS.endEncapsulation();
            byte[] data = outS.finished();

            inS = new Ice.InputStream(communicator, data);
            inS.startEncapsulation();
            test(inS.readBool());
            inS.endEncapsulation();

            inS = new Ice.InputStream(communicator, data);
            inS.startEncapsulation();
            test(inS.readBool());
            inS.endEncapsulation();
        }

        {
            byte[] data = [];
            inS = new Ice.InputStream(communicator, data);
            try
            {
                inS.readBool();
                test(false);
            }
            catch (Ice.MarshalException)
            {
            }
        }

        {
            outS = new Ice.OutputStream(communicator);
            outS.writeBool(true);
            byte[] data = outS.finished();
            inS = new Ice.InputStream(communicator, data);
            test(inS.readBool());
        }

        {
            outS = new Ice.OutputStream(communicator);
            outS.writeByte(1);
            byte[] data = outS.finished();
            inS = new Ice.InputStream(communicator, data);
            test(inS.readByte() == 1);
        }

        {
            outS = new Ice.OutputStream(communicator);
            outS.writeShort(2);
            byte[] data = outS.finished();
            inS = new Ice.InputStream(communicator, data);
            test(inS.readShort() == 2);
        }

        {
            outS = new Ice.OutputStream(communicator);
            outS.writeInt(3);
            byte[] data = outS.finished();
            inS = new Ice.InputStream(communicator, data);
            test(inS.readInt() == 3);
        }

        {
            outS = new Ice.OutputStream(communicator);
            outS.writeLong(4);
            byte[] data = outS.finished();
            inS = new Ice.InputStream(communicator, data);
            test(inS.readLong() == 4);
        }

        {
            outS = new Ice.OutputStream(communicator);
            outS.writeFloat(5.0f);
            byte[] data = outS.finished();
            inS = new Ice.InputStream(communicator, data);
            test(inS.readFloat() == 5.0f);
        }

        {
            outS = new Ice.OutputStream(communicator);
            outS.writeDouble(6.0);
            byte[] data = outS.finished();
            inS = new Ice.InputStream(communicator, data);
            test(inS.readDouble() == 6.0);
        }

        {
            outS = new Ice.OutputStream(communicator);
            outS.writeString("hello world");
            byte[] data = outS.finished();
            inS = new Ice.InputStream(communicator, data);
            test(inS.readString() == "hello world");
        }

        output.WriteLine("ok");

        output.Write("testing constructed types... ");
        output.Flush();
        {
            outS = new Ice.OutputStream(communicator);
            Test.MyEnumHelper.write(outS, Test.MyEnum.enum3);
            byte[] data = outS.finished();
            inS = new Ice.InputStream(communicator, data);
            Test.MyEnum e = Test.MyEnumHelper.read(inS);
            test(e == Test.MyEnum.enum3);
        }

        {
            outS = new Ice.OutputStream(communicator);
            var s = new Test.LargeStruct();
            s.bo = true;
            s.by = 1;
            s.sh = 2;
            s.i = 3;
            s.l = 4;
            s.f = 5.0f;
            s.d = 6.0;
            s.str = "7";
            s.e = Test.MyEnum.enum2;
            s.p = Test.MyInterfacePrxHelper.uncheckedCast(communicator.stringToProxy("test:default"));
            Test.LargeStruct.ice_write(outS, s);
            byte[] data = outS.finished();
            var s2 = Test.LargeStruct.ice_read(new Ice.InputStream(communicator, data));
            test(s2.Equals(s));
        }

        {
            outS = new Ice.OutputStream(communicator);
            var o = new Test.OptionalClass();
            o.bo = true;
            o.by = 5;
            o.sh = 4;
            o.i = 3;
            outS.writeValue(o);
            outS.writePendingValues();
            byte[] data = outS.finished();
            inS = new Ice.InputStream(communicator, data);
            var cb = new TestReadValueCallback();
            inS.readValue(cb.invoke);
            inS.readPendingValues();
            var o2 = (Test.OptionalClass)cb.obj;
            test(o2.bo == o.bo);
            test(o2.by == o.by);
            if (communicator.getProperties().getIceProperty("Ice.Default.EncodingVersion") == "1.0")
            {
                test(!o2.sh.HasValue);
                test(!o2.i.HasValue);
            }
            else
            {
                test(o2.sh.Value == o.sh.Value);
                test(o2.i.Value == o.i.Value);
            }
        }

        {
            outS = new Ice.OutputStream(Ice.Util.Encoding_1_0);
            var o = new Test.OptionalClass();
            o.bo = true;
            o.by = 5;
            o.sh = 4;
            o.i = 3;
            outS.writeValue(o);
            outS.writePendingValues();
            byte[] data = outS.finished();
            inS = new Ice.InputStream(communicator, Ice.Util.Encoding_1_0, data);
            var cb = new TestReadValueCallback();
            inS.readValue(cb.invoke);
            inS.readPendingValues();
            var o2 = (Test.OptionalClass)cb.obj;
            test(o2.bo == o.bo);
            test(o2.by == o.by);
            test(!o2.sh.HasValue);
            test(!o2.i.HasValue);
        }

        {
            bool[] arr = { true, false, true, false };
            outS = new Ice.OutputStream(communicator);
            Ice.BoolSeqHelper.write(outS, arr);
            byte[] data = outS.finished();
            inS = new Ice.InputStream(communicator, data);
            bool[] arr2 = Ice.BoolSeqHelper.read(inS);
            test(Compare(arr2, arr));

            bool[][] arrS = { arr, [], arr };
            outS = new Ice.OutputStream(communicator);
            Test.BoolSSHelper.write(outS, arrS);
            data = outS.finished();
            inS = new Ice.InputStream(communicator, data);
            bool[][] arr2S = Test.BoolSSHelper.read(inS);
            test(Compare(arr2S, arrS));
        }

        {
            // A bool encoded as a byte other than 0 or 1 is rejected.
            foreach (byte invalid in new byte[] { 2, 0xff })
            {
                inS = new Ice.InputStream(communicator, [invalid]);
                try
                {
                    inS.readBool();
                    test(false);
                }
                catch (Ice.MarshalException)
                {
                }

                inS = new Ice.InputStream(communicator, [3, 0, 1, invalid]);
                try
                {
                    Ice.BoolSeqHelper.read(inS);
                    test(false);
                }
                catch (Ice.MarshalException)
                {
                }
            }
        }

        {
            byte[] arr = { 0x01, 0x11, 0x12, 0x22 };
            outS = new Ice.OutputStream(communicator);
            Ice.ByteSeqHelper.write(outS, arr);
            byte[] data = outS.finished();
            inS = new Ice.InputStream(communicator, data);
            byte[] arr2 = Ice.ByteSeqHelper.read(inS);
            test(Compare(arr2, arr));

            byte[][] arrS = { arr, [], arr };
            outS = new Ice.OutputStream(communicator);
            Test.ByteSSHelper.write(outS, arrS);
            data = outS.finished();
            inS = new Ice.InputStream(communicator, data);
            byte[][] arr2S = Test.ByteSSHelper.read(inS);
            test(Compare(arr2S, arrS));
        }

        {
            short[] arr = { 0x01, 0x11, 0x12, 0x22 };
            outS = new Ice.OutputStream(communicator);
            Ice.ShortSeqHelper.write(outS, arr);
            byte[] data = outS.finished();
            inS = new Ice.InputStream(communicator, data);
            short[] arr2 = Ice.ShortSeqHelper.read(inS);
            test(Compare(arr2, arr));

            short[][] arrS = { arr, [], arr };
            outS = new Ice.OutputStream(communicator);
            Test.ShortSSHelper.write(outS, arrS);
            data = outS.finished();
            inS = new Ice.InputStream(communicator, data);
            short[][] arr2S = Test.ShortSSHelper.read(inS);
            test(Compare(arr2S, arrS));
        }

        {
            int[] arr = { 0x01, 0x11, 0x12, 0x22 };
            outS = new Ice.OutputStream(communicator);
            Ice.IntSeqHelper.write(outS, arr);
            byte[] data = outS.finished();
            inS = new Ice.InputStream(communicator, data);
            int[] arr2 = Ice.IntSeqHelper.read(inS);
            test(Compare(arr2, arr));

            int[][] arrS = { arr, [], arr };
            outS = new Ice.OutputStream(communicator);
            Test.IntSSHelper.write(outS, arrS);
            data = outS.finished();
            inS = new Ice.InputStream(communicator, data);
            int[][] arr2S = Test.IntSSHelper.read(inS);
            test(Compare(arr2S, arrS));
        }

        {
            long[] arr = { 0x01, 0x11, 0x12, 0x22 };
            outS = new Ice.OutputStream(communicator);
            Ice.LongSeqHelper.write(outS, arr);
            byte[] data = outS.finished();
            inS = new Ice.InputStream(communicator, data);
            long[] arr2 = Ice.LongSeqHelper.read(inS);
            test(Compare(arr2, arr));

            long[][] arrS = { arr, [], arr };
            outS = new Ice.OutputStream(communicator);
            Test.LongSSHelper.write(outS, arrS);
            data = outS.finished();
            inS = new Ice.InputStream(communicator, data);
            long[][] arr2S = Test.LongSSHelper.read(inS);
            test(Compare(arr2S, arrS));
        }

        {
            float[] arr = { 1, 2, 3, 4 };
            outS = new Ice.OutputStream(communicator);
            Ice.FloatSeqHelper.write(outS, arr);
            byte[] data = outS.finished();
            inS = new Ice.InputStream(communicator, data);
            float[] arr2 = Ice.FloatSeqHelper.read(inS);
            test(Compare(arr2, arr));

            float[][] arrS = { arr, [], arr };
            outS = new Ice.OutputStream(communicator);
            Test.FloatSSHelper.write(outS, arrS);
            data = outS.finished();
            inS = new Ice.InputStream(communicator, data);
            float[][] arr2S = Test.FloatSSHelper.read(inS);
            test(Compare(arr2S, arrS));
        }

        {
            double[] arr = { 1, 2, 3, 4 };
            outS = new Ice.OutputStream(communicator);
            Ice.DoubleSeqHelper.write(outS, arr);
            byte[] data = outS.finished();
            inS = new Ice.InputStream(communicator, data);
            double[] arr2 = Ice.DoubleSeqHelper.read(inS);
            test(Compare(arr2, arr));

            double[][] arrS = { arr, [], arr };
            outS = new Ice.OutputStream(communicator);
            Test.DoubleSSHelper.write(outS, arrS);
            data = outS.finished();
            inS = new Ice.InputStream(communicator, data);
            double[][] arr2S = Test.DoubleSSHelper.read(inS);
            test(Compare(arr2S, arrS));
        }

        {
            string[] arr = { "string1", "string2", "string3", "string4" };
            outS = new Ice.OutputStream(communicator);
            Ice.StringSeqHelper.write(outS, arr);
            byte[] data = outS.finished();
            inS = new Ice.InputStream(communicator, data);
            string[] arr2 = Ice.StringSeqHelper.read(inS);
            test(Compare(arr2, arr));

            string[][] arrS = { arr, [], arr };
            outS = new Ice.OutputStream(communicator);
            Test.StringSSHelper.write(outS, arrS);
            data = outS.finished();
            inS = new Ice.InputStream(communicator, data);
            string[][] arr2S = Test.StringSSHelper.read(inS);
            test(Compare(arr2S, arrS));
        }

        {
            Test.MyEnum[] arr = { Test.MyEnum.enum3, Test.MyEnum.enum2, Test.MyEnum.enum1, Test.MyEnum.enum2 };
            outS = new Ice.OutputStream(communicator);
            Test.MyEnumSHelper.write(outS, arr);
            byte[] data = outS.finished();
            inS = new Ice.InputStream(communicator, data);
            Test.MyEnum[] arr2 = Test.MyEnumSHelper.read(inS);
            test(Compare(arr2, arr));

            Test.MyEnum[][] arrS = { arr, [], arr };
            outS = new Ice.OutputStream(communicator);
            Test.MyEnumSSHelper.write(outS, arrS);
            data = outS.finished();
            inS = new Ice.InputStream(communicator, data);
            Test.MyEnum[][] arr2S = Test.MyEnumSSHelper.read(inS);
            test(Compare(arr2S, arrS));
        }

        var largeStructArray = new Test.LargeStruct[3];
        for (int i = 0; i < largeStructArray.Length; ++i)
        {
            largeStructArray[i] = new Test.LargeStruct();
            largeStructArray[i].bo = true;
            largeStructArray[i].by = 1;
            largeStructArray[i].sh = 2;
            largeStructArray[i].i = 3;
            largeStructArray[i].l = 4;
            largeStructArray[i].f = 5.0f;
            largeStructArray[i].d = 6.0;
            largeStructArray[i].str = "7";
            largeStructArray[i].e = Test.MyEnum.enum2;
            largeStructArray[i].p =
                Test.MyInterfacePrxHelper.uncheckedCast(communicator.stringToProxy("test:default"));
        }

        var myClassArray = new Test.MyClass[4];
        for (int i = 0; i < myClassArray.Length; ++i)
        {
            myClassArray[i] = new Test.MyClass();
            myClassArray[i].c = myClassArray[i];
            myClassArray[i].o = myClassArray[i];
            myClassArray[i].s = new Test.LargeStruct();
            myClassArray[i].s.e = Test.MyEnum.enum2;
            myClassArray[i].seq1 = [true, false, true, false];
            myClassArray[i].seq2 = [1, 2, 3, 4];
            myClassArray[i].seq3 = [1, 2, 3, 4];
            myClassArray[i].seq4 = [1, 2, 3, 4];
            myClassArray[i].seq5 = [1, 2, 3, 4];
            myClassArray[i].seq6 = [1, 2, 3, 4];
            myClassArray[i].seq7 = [1, 2, 3, 4];
            myClassArray[i].seq8 = ["string1", "string2", "string3", "string4"];
            myClassArray[i].seq9 = [Test.MyEnum.enum3, Test.MyEnum.enum2, Test.MyEnum.enum1];
            myClassArray[i].seq10 = new Test.MyClass[4]; // null elements.
            myClassArray[i].d = new Dictionary<string, Test.MyClass>
            {
                ["hi"] = myClassArray[i]
            };
        }

        {
            outS = new Ice.OutputStream(communicator);
            Test.MyClassSHelper.write(outS, myClassArray);
            outS.writePendingValues();
            byte[] data = outS.finished();
            inS = new Ice.InputStream(communicator, data);
            Test.MyClass[] arr2 = Test.MyClassSHelper.read(inS);
            inS.readPendingValues();
            test(arr2.Length == myClassArray.Length);
            for (int i = 0; i < arr2.Length; ++i)
            {
                test(arr2[i] != null);
                test(arr2[i].c == arr2[i]);
                test(arr2[i].o == arr2[i]);
                test(arr2[i].s.e == Test.MyEnum.enum2);
                test(Compare(arr2[i].seq1, myClassArray[i].seq1));
                test(Compare(arr2[i].seq2, myClassArray[i].seq2));
                test(Compare(arr2[i].seq3, myClassArray[i].seq3));
                test(Compare(arr2[i].seq4, myClassArray[i].seq4));
                test(Compare(arr2[i].seq5, myClassArray[i].seq5));
                test(Compare(arr2[i].seq6, myClassArray[i].seq6));
                test(Compare(arr2[i].seq7, myClassArray[i].seq7));
                test(Compare(arr2[i].seq8, myClassArray[i].seq8));
                test(Compare(arr2[i].seq9, myClassArray[i].seq9));
                test(arr2[i].d["hi"].Equals(arr2[i]));
            }

            Test.MyClass[][] arrS = { myClassArray, [], myClassArray };
            outS = new Ice.OutputStream(communicator);
            Test.MyClassSSHelper.write(outS, arrS);
            outS.writePendingValues();
            data = outS.finished();
            inS = new Ice.InputStream(communicator, data);
            Test.MyClass[][] arr2S = Test.MyClassSSHelper.read(inS);
            inS.readPendingValues();
            test(arr2S.Length == arrS.Length);
            test(arr2S[0].Length == arrS[0].Length);
            test(arr2S[1].Length == arrS[1].Length);
            test(arr2S[2].Length == arrS[2].Length);

            for (int j = 0; j < arr2S.Length; ++j)
            {
                for (int k = 0; k < arr2S[j].Length; ++k)
                {
                    test(arr2S[j][k].c == arr2S[j][k]);
                    test(arr2S[j][k].o == arr2S[j][k]);
                    test(arr2S[j][k].s.e == Test.MyEnum.enum2);
                    test(Compare(arr2S[j][k].seq1, myClassArray[k].seq1));
                    test(Compare(arr2S[j][k].seq2, myClassArray[k].seq2));
                    test(Compare(arr2S[j][k].seq3, myClassArray[k].seq3));
                    test(Compare(arr2S[j][k].seq4, myClassArray[k].seq4));
                    test(Compare(arr2S[j][k].seq5, myClassArray[k].seq5));
                    test(Compare(arr2S[j][k].seq6, myClassArray[k].seq6));
                    test(Compare(arr2S[j][k].seq7, myClassArray[k].seq7));
                    test(Compare(arr2S[j][k].seq8, myClassArray[k].seq8));
                    test(Compare(arr2S[j][k].seq9, myClassArray[k].seq9));
                    test(arr2S[j][k].d["hi"].Equals(arr2S[j][k]));
                }
            }
        }

        {
            outS = new Ice.OutputStream(communicator);
            var obj = new Test.MyClass();
            obj.s = new Test.LargeStruct();
            obj.s.e = Test.MyEnum.enum2;
            var writer = new TestValueWriter(obj);
            outS.writeValue(writer);
            outS.writePendingValues();
            byte[] data = outS.finished();
            test(writer.called);
            customSliceLoader.useReader = true;
            inS = new Ice.InputStream(communicator, data);
            var cb = new TestReadValueCallback();
            inS.readValue(cb.invoke);
            inS.readPendingValues();
            test(cb.obj != null);
            test(cb.obj is TestValueReader);
            var reader = (TestValueReader)cb.obj;
            test(reader.called);
            test(reader.obj != null);
            test(reader.obj.s.e == Test.MyEnum.enum2);
            customSliceLoader.useReader = false;
        }

        {
            outS = new Ice.OutputStream(communicator);
            var ex = new Test.MyException();

            var c = new Test.MyClass();
            c.c = c;
            c.o = c;
            c.s = new Test.LargeStruct();
            c.s.e = Test.MyEnum.enum2;
            c.seq1 = [true, false, true, false];
            c.seq2 = [1, 2, 3, 4];
            c.seq3 = [1, 2, 3, 4];
            c.seq4 = [1, 2, 3, 4];
            c.seq5 = [1, 2, 3, 4];
            c.seq6 = [1, 2, 3, 4];
            c.seq7 = [1, 2, 3, 4];
            c.seq8 = ["string1", "string2", "string3", "string4"];
            c.seq9 = [Test.MyEnum.enum3, Test.MyEnum.enum2, Test.MyEnum.enum1];
            c.seq10 = new Test.MyClass[4]; // null elements.
            c.d = new Dictionary<string, Test.MyClass>
            {
                { "hi", c }
            };

            ex.c = c;

            outS.writeException(ex);
            byte[] data = outS.finished();

            inS = new Ice.InputStream(communicator, data);
            try
            {
                inS.throwException();
                test(false);
            }
            catch (Test.MyException ex1)
            {
                test(ex1.c.s.e == c.s.e);
                test(Compare(ex1.c.seq1, c.seq1));
                test(Compare(ex1.c.seq2, c.seq2));
                test(Compare(ex1.c.seq3, c.seq3));
                test(Compare(ex1.c.seq4, c.seq4));
                test(Compare(ex1.c.seq5, c.seq5));
                test(Compare(ex1.c.seq6, c.seq6));
                test(Compare(ex1.c.seq7, c.seq7));
                test(Compare(ex1.c.seq8, c.seq8));
                test(Compare(ex1.c.seq9, c.seq9));
            }
            catch (Ice.UserException)
            {
                test(false);
            }
        }

        {
            var dict = new Dictionary<byte, bool>
            {
                { 4, true },
                { 1, false }
            };
            outS = new Ice.OutputStream(communicator);
            Test.ByteBoolDHelper.write(outS, dict);
            byte[] data = outS.finished();
            inS = new Ice.InputStream(communicator, data);
            Dictionary<byte, bool> dict2 = Test.ByteBoolDHelper.read(inS);
            test(Internal.DictionaryExtensions.DictionaryEqual(dict2, dict));
        }

        {
            var dict = new Dictionary<short, int>
            {
                { 1, 9 },
                { 4, 8 }
            };
            outS = new Ice.OutputStream(communicator);
            Test.ShortIntDHelper.write(outS, dict);
            byte[] data = outS.finished();
            inS = new Ice.InputStream(communicator, data);
            Dictionary<short, int> dict2 = Test.ShortIntDHelper.read(inS);
            test(Internal.DictionaryExtensions.DictionaryEqual(dict2, dict));
        }

        {
            var dict = new Dictionary<long, float>
            {
                { 123809828, 0.51f },
                { 123809829, 0.56f }
            };
            outS = new Ice.OutputStream(communicator);
            Test.LongFloatDHelper.write(outS, dict);
            byte[] data = outS.finished();
            inS = new Ice.InputStream(communicator, data);
            Dictionary<long, float> dict2 = Test.LongFloatDHelper.read(inS);
            test(Internal.DictionaryExtensions.DictionaryEqual(dict2, dict));
        }

        {
            var dict = new Dictionary<string, string>
            {
                { "key1", "value1" },
                { "key2", "value2" }
            };
            outS = new Ice.OutputStream(communicator);
            Test.StringStringDHelper.write(outS, dict);
            byte[] data = outS.finished();
            inS = new Ice.InputStream(communicator, data);
            Dictionary<string, string> dict2 = Test.StringStringDHelper.read(inS);
            test(Internal.DictionaryExtensions.DictionaryEqual(dict2, dict));
        }

        {
            var dict = new Dictionary<string, Test.MyClass>();
            var c = new Test.MyClass();
            c.s = new Test.LargeStruct();
            c.s.e = Test.MyEnum.enum2;
            dict.Add("key1", c);
            c = new Test.MyClass();
            c.s = new Test.LargeStruct();
            c.s.e = Test.MyEnum.enum3;
            dict.Add("key2", c);
            outS = new Ice.OutputStream(communicator);
            Test.StringMyClassDHelper.write(outS, dict);
            outS.writePendingValues();
            byte[] data = outS.finished();
            inS = new Ice.InputStream(communicator, data);
            Dictionary<string, Test.MyClass> dict2 = Test.StringMyClassDHelper.read(inS);
            inS.readPendingValues();
            test(dict2.Count == dict.Count);
            test(dict2["key1"].s.e == Test.MyEnum.enum2);
            test(dict2["key2"].s.e == Test.MyEnum.enum3);
        }

        {
            bool[] arr = { true, false, true, false };
            outS = new Ice.OutputStream(communicator);
            var l = new List<bool>(arr);
            Test.BoolListHelper.write(outS, l);
            byte[] data = outS.finished();
            inS = new Ice.InputStream(communicator, data);
            List<bool> l2 = Test.BoolListHelper.read(inS);
            test(Compare(l, l2));
        }

        {
            byte[] arr = { 0x01, 0x11, 0x12, 0x22 };
            outS = new Ice.OutputStream(communicator);
            var l = new List<byte>(arr);
            Test.ByteListHelper.write(outS, l);
            byte[] data = outS.finished();
            inS = new Ice.InputStream(communicator, data);
            List<byte> l2 = Test.ByteListHelper.read(inS);
            test(Compare(l2, l));
        }

        {
            Test.MyEnum[] arr = { Test.MyEnum.enum3, Test.MyEnum.enum2, Test.MyEnum.enum1, Test.MyEnum.enum2 };
            outS = new Ice.OutputStream(communicator);
            var l = new List<Test.MyEnum>(arr);
            Test.MyEnumListHelper.write(outS, l);
            byte[] data = outS.finished();
            inS = new Ice.InputStream(communicator, data);
            List<Test.MyEnum> l2 = Test.MyEnumListHelper.read(inS);
            test(Compare(l2, l));
        }

        {
            outS = new Ice.OutputStream(communicator);
            var l = new List<Test.LargeStruct>(largeStructArray);
            Test.LargeStructListHelper.write(outS, l);
            byte[] data = outS.finished();
            inS = new Ice.InputStream(communicator, data);
            List<Test.LargeStruct> l2 = Test.LargeStructListHelper.read(inS);
            test(l2.Count == l.Count);
            for (int i = 0; i < l2.Count; ++i)
            {
                test(l2[i].Equals(largeStructArray[i]));
            }
        }

        {
            outS = new Ice.OutputStream(communicator);
            var l = new List<Test.MyClass>(myClassArray);
            Test.MyClassListHelper.write(outS, l);
            outS.writePendingValues();
            byte[] data = outS.finished();
            inS = new Ice.InputStream(communicator, data);
            List<Test.MyClass> l2 = Test.MyClassListHelper.read(inS);
            inS.readPendingValues();
            test(l2.Count == l.Count);
            for (int i = 0; i < l2.Count; ++i)
            {
                test(l2[i] != null);
                test(l2[i].c == l2[i]);
                test(l2[i].o == l2[i]);
                test(l2[i].s.e == Test.MyEnum.enum2);
                test(Compare(l2[i].seq1, l[i].seq1));
                test(Compare(l2[i].seq2, l[i].seq2));
                test(Compare(l2[i].seq3, l[i].seq3));
                test(Compare(l2[i].seq4, l[i].seq4));
                test(Compare(l2[i].seq5, l[i].seq5));
                test(Compare(l2[i].seq6, l[i].seq6));
                test(Compare(l2[i].seq7, l[i].seq7));
                test(Compare(l2[i].seq8, l[i].seq8));
                test(Compare(l2[i].seq9, l[i].seq9));
                test(l2[i].d["hi"].Equals(l2[i]));
            }
        }

        {
            var arr = new Test.MyInterfacePrx[2];
            arr[0] = Test.MyInterfacePrxHelper.uncheckedCast(communicator.stringToProxy("zero"));
            arr[1] = Test.MyInterfacePrxHelper.uncheckedCast(communicator.stringToProxy("one"));
            outS = new Ice.OutputStream(communicator);
            var l = new List<Test.MyInterfacePrx>(arr);
            Test.MyInterfaceProxyListHelper.write(outS, l);
            byte[] data = outS.finished();
            inS = new Ice.InputStream(communicator, data);
            List<Test.MyInterfacePrx> l2 = Test.MyInterfaceProxyListHelper.read(inS);
            test(Compare(l2, l));
        }

        {
            short[] arr = { 0x01, 0x11, 0x12, 0x22 };
            outS = new Ice.OutputStream(communicator);
            var l = new LinkedList<short>(arr);
            Test.ShortLinkedListHelper.write(outS, l);
            byte[] data = outS.finished();
            inS = new Ice.InputStream(communicator, data);
            LinkedList<short> l2 = Test.ShortLinkedListHelper.read(inS);
            test(Compare(l2, l));
        }

        {
            int[] arr = { 0x01, 0x11, 0x12, 0x22 };
            outS = new Ice.OutputStream(communicator);
            var l = new LinkedList<int>(arr);
            Test.IntLinkedListHelper.write(outS, l);
            byte[] data = outS.finished();
            inS = new Ice.InputStream(communicator, data);
            LinkedList<int> l2 = Test.IntLinkedListHelper.read(inS);
            test(Compare(l2, l));
        }

        {
            Test.MyEnum[] arr = { Test.MyEnum.enum3, Test.MyEnum.enum2, Test.MyEnum.enum1, Test.MyEnum.enum2 };
            outS = new Ice.OutputStream(communicator);
            var l = new LinkedList<Test.MyEnum>(arr);
            Test.MyEnumLinkedListHelper.write(outS, l);
            byte[] data = outS.finished();
            inS = new Ice.InputStream(communicator, data);
            LinkedList<Test.MyEnum> l2 = Test.MyEnumLinkedListHelper.read(inS);
            test(Compare(l2, l));
        }

        {
            outS = new Ice.OutputStream(communicator);
            var l = new LinkedList<Test.LargeStruct>(largeStructArray);
            Test.LargeStructLinkedListHelper.write(outS, l);
            byte[] data = outS.finished();
            inS = new Ice.InputStream(communicator, data);
            LinkedList<Test.LargeStruct> l2 = Test.LargeStructLinkedListHelper.read(inS);
            test(l2.Count == l.Count);
            LinkedList<Test.LargeStruct>.Enumerator e = l.GetEnumerator();
            LinkedList<Test.LargeStruct>.Enumerator e2 = l2.GetEnumerator();
            while (e.MoveNext() && e2.MoveNext())
            {
                test(e.Current.Equals(e2.Current));
            }
        }

        {
            long[] arr = { 0x01, 0x11, 0x12, 0x22 };
            outS = new Ice.OutputStream(communicator);
            var l = new Stack<long>(arr);
            Test.LongStackHelper.write(outS, l);
            byte[] data = outS.finished();
            inS = new Ice.InputStream(communicator, data);
            Stack<long> l2 = Test.LongStackHelper.read(inS);
            test(Compare(l2, l));
        }

        {
            float[] arr = { 1, 2, 3, 4 };
            outS = new Ice.OutputStream(communicator);
            var l = new Stack<float>(arr);
            Test.FloatStackHelper.write(outS, l);
            byte[] data = outS.finished();
            inS = new Ice.InputStream(communicator, data);
            Stack<float> l2 = Test.FloatStackHelper.read(inS);
            test(Compare(l2, l));
        }

        {
            outS = new Ice.OutputStream(communicator);
            var l = new Stack<Test.LargeStruct>(largeStructArray);
            Test.LargeStructStackHelper.write(outS, l);
            byte[] data = outS.finished();
            inS = new Ice.InputStream(communicator, data);
            Stack<Test.LargeStruct> l2 = Test.LargeStructStackHelper.read(inS);
            test(l2.Count == l.Count);
            Stack<Test.LargeStruct>.Enumerator e = l.GetEnumerator();
            Stack<Test.LargeStruct>.Enumerator e2 = l2.GetEnumerator();
            while (e.MoveNext() && e2.MoveNext())
            {
                test(e.Current.Equals(e2.Current));
            }
        }

        {
            var arr = new Test.MyInterfacePrx[2];
            arr[0] = Test.MyInterfacePrxHelper.uncheckedCast(communicator.stringToProxy("zero"));
            arr[1] = Test.MyInterfacePrxHelper.uncheckedCast(communicator.stringToProxy("one"));
            outS = new Ice.OutputStream(communicator);
            var l = new Stack<Test.MyInterfacePrx>(arr);
            Test.MyInterfaceProxyStackHelper.write(outS, l);
            byte[] data = outS.finished();
            inS = new Ice.InputStream(communicator, data);
            Stack<Test.MyInterfacePrx> l2 = Test.MyInterfaceProxyStackHelper.read(inS);
            test(Compare(l2, l));
        }

        {
            double[] arr = { 1, 2, 3, 4 };
            outS = new Ice.OutputStream(communicator);
            var l = new Queue<double>(arr);
            Test.DoubleQueueHelper.write(outS, l);
            byte[] data = outS.finished();
            inS = new Ice.InputStream(communicator, data);
            Queue<double> l2 = Test.DoubleQueueHelper.read(inS);
            test(Compare(l2, l));
        }

        {
            string[] arr = { "string1", "string2", "string3", "string4" };
            outS = new Ice.OutputStream(communicator);
            var l = new Queue<string>(arr);
            Test.StringQueueHelper.write(outS, l);
            byte[] data = outS.finished();
            inS = new Ice.InputStream(communicator, data);
            Queue<string> l2 = Test.StringQueueHelper.read(inS);
            test(Compare(l2, l));
        }

        {
            outS = new Ice.OutputStream(communicator);
            var l = new Queue<Test.LargeStruct>(largeStructArray);
            Test.LargeStructQueueHelper.write(outS, l);
            byte[] data = outS.finished();
            inS = new Ice.InputStream(communicator, data);
            Queue<Test.LargeStruct> l2 = Test.LargeStructQueueHelper.read(inS);
            test(l2.Count == l.Count);
            Queue<Test.LargeStruct>.Enumerator e = l.GetEnumerator();
            Queue<Test.LargeStruct>.Enumerator e2 = l2.GetEnumerator();
            while (e.MoveNext() && e2.MoveNext())
            {
                test(e.Current.Equals(e2.Current));
            }
        }

        {
            string[] arr = { "string1", "string2", "string3", "string4" };
            string[][] arrS = { arr, [], arr };
            outS = new Ice.OutputStream(communicator);
            var l = new List<string[]>(arrS);
            Test.StringSListHelper.write(outS, l);
            byte[] data = outS.finished();
            inS = new Ice.InputStream(communicator, data);
            List<string[]> l2 = Test.StringSListHelper.read(inS);
            test(Compare(l2, l));
        }

        {
            string[] arr = { "string1", "string2", "string3", "string4" };
            string[][] arrS = { arr, [], arr };
            outS = new Ice.OutputStream(communicator);
            var l = new Stack<string[]>(arrS);
            Test.StringSStackHelper.write(outS, l);
            byte[] data = outS.finished();
            inS = new Ice.InputStream(communicator, data);
            Stack<string[]> l2 = Test.StringSStackHelper.read(inS);
            test(Compare(l2, l));
        }

        {
            var dict = new SortedDictionary<string, string>
            {
                { "key1", "value1" },
                { "key2", "value2" }
            };
            outS = new Ice.OutputStream(communicator);
            Test.SortedStringStringDHelper.write(outS, dict);
            byte[] data = outS.finished();
            inS = new Ice.InputStream(communicator, data);
            SortedDictionary<string, string> dict2 = Test.SortedStringStringDHelper.read(inS);
            test(Internal.DictionaryExtensions.DictionaryEqual(dict2, dict));
        }

        output.WriteLine("ok");

        output.Write("testing sequence size validation... ");
        output.Flush();
        {
            // A peer-supplied sequence size must be validated so that 'size * minWireSize' cannot
            // overflow a 32-bit int and defeat the bounds check in readAndCheckSeqSize.
            outS = new Ice.OutputStream(communicator);
            outS.writeSize(0x10000000); // 268435456; * 8 (the min wire size of a long) overflows a 32-bit int.
            byte[] data = outS.finished();
            inS = new Ice.InputStream(communicator, data);
            try
            {
                inS.readAndCheckSeqSize(8); // 8 is the min wire size of a sequence<long> element.
                test(false);
            }
            catch (Ice.MarshalException)
            {
            }
        }

        output.WriteLine("ok");

        output.Write("testing class reference in an exception without class instances... ");
        output.Flush();
        {
            // A 1.0 exception with usesClasses false: no instance follows the slice that references instance 1.
            outS = new Ice.OutputStream(Ice.Util.Encoding_1_0);
            outS.writeBool(false);
            outS.writeString("::Test::MyException");
            outS.writeInt(8); // the size of the slice: this size and the class reference
            outS.writeInt(-1);
            byte[] data = outS.finished();
            inS = new Ice.InputStream(communicator, Ice.Util.Encoding_1_0, data);
            try
            {
                inS.throwException();
                test(false);
            }
            catch (Ice.MarshalException)
            {
            }
        }

        output.WriteLine("ok");

        output.Write("testing class instance index validation... ");
        output.Flush();
        {
            // The 1.1 encoding gives index 2 to the first instance, so no instance has this index yet.
            outS = new Ice.OutputStream(Ice.Util.Encoding_1_1);
            outS.writeSize(2);
            byte[] data = outS.finished();
            inS = new Ice.InputStream(communicator, Ice.Util.Encoding_1_1, data);
            try
            {
                inS.readValue(new TestReadValueCallback().invoke);
                test(false);
            }
            catch (Ice.MarshalException)
            {
            }
        }

        output.WriteLine("ok");
        return 0;
    }
}
