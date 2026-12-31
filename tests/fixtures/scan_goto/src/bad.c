int bad(int value)
{
    const char *text = "/*";
    if (value < 0) {
        goto done;
    }
    value += text[0]; /* The string above must not hide the jump. */
done:
    return value;
}
