package org.xmlpull.v1;

public interface XmlPullParser {
  int next() throws XmlPullParserException, java.io.IOException;

  String getName();

  int getDepth();

  void setInput(java.io.Reader in) throws XmlPullParserException;

  String getAttributeValue(String namespace, String name);
}
