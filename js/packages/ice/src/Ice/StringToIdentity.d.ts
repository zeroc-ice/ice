// Copyright (c) ZeroC, Inc.

declare module "@zeroc/ice" {
    namespace Ice {
        /**
         * Converts a string to an object identity.
         *
         * @param s - The string to convert.
         * @returns The converted object identity. Its name is never empty.
         * @throws {@link ParseException} - Thrown when the string cannot be parsed, or when the name of the
         * identity is empty.
         */
        function stringToIdentity(s: string): Identity;
    }
}
