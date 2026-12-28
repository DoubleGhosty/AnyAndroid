package aa.host.services;

import java.io.ByteArrayInputStream;
import java.security.GeneralSecurityException;
import java.security.PublicKey;
import java.security.SecureRandom;
import java.security.Signature;
import java.security.cert.CertPath;
import java.security.cert.CertPathBuilder;
import java.security.cert.CertPathValidator;
import java.security.cert.CertStore;
import java.security.cert.CertificateException;
import java.security.cert.CertificateFactory;
import java.security.cert.CollectionCertStoreParameters;
import java.security.cert.PKIXBuilderParameters;
import java.security.cert.TrustAnchor;
import java.security.cert.X509CertSelector;
import java.security.cert.X509Certificate;
import java.util.ArrayList;
import java.util.Base64;
import java.util.Collections;
import java.util.Date;
import java.util.List;
import org.w3c.dom.Element;
import org.w3c.dom.Node;

/**
 * The two files a recovery agent gives to RecoveryController.initRecoveryService: the certificates
 * of its key recovery service and their signature (CertXml, SigXml and CertUtils of
 * com.android.server.locksettings.recoverablekeystore.certificate, android-17.0.0_r1).
 */
final class RecoveryCertificates {
  /** CertParsingException: a file that is not what it should be. */
  static final class ParsingException extends Exception {
    ParsingException(String message) {
      super(message);
    }

    ParsingException(Exception cause) {
      super(cause);
    }
  }

  /** CertValidationException: a certificate or a signature that does not hold. */
  static final class ValidationException extends Exception {
    ValidationException(String message) {
      super(message);
    }

    ValidationException(Exception cause) {
      super(cause);
    }
  }

  private enum MustExist { UNENFORCED, EXACTLY_ONE, AT_LEAST_ONE }

  final long serial;
  private final List<X509Certificate> intermediates;
  private final List<X509Certificate> endpoints;

  private RecoveryCertificates(long serial, List<X509Certificate> intermediates, List<X509Certificate> endpoints) {
    this.serial = serial;
    this.intermediates = intermediates;
    this.endpoints = endpoints;
  }

  /** CertXml.parse; a serial that is not a number is a NumberFormatException, as in AOSP. */
  static RecoveryCertificates parse(byte[] file) throws ParsingException {
    Element root = root(file);
    long serial = Long.parseLong(contents(MustExist.EXACTLY_ONE, root, "metadata", "serial").get(0));
    return new RecoveryCertificates(serial, certificates(MustExist.UNENFORCED, root, "intermediates", "cert"),
        certificates(MustExist.AT_LEAST_ONE, root, "endpoints", "cert"));
  }

  /** CertXml.getRandomEndpointCert: the path to one of the service's certificates, once validated. */
  CertPath randomEndpoint(X509Certificate trustedRoot, Date date) throws ValidationException {
    return validate(date, trustedRoot, intermediates, endpoints.get(new SecureRandom().nextInt(endpoints.size())));
  }

  /** SigXml.parse, then verifyFileSignature: the signer's certificate holds, and signed these bytes. */
  static void verifySignature(byte[] sigFile, byte[] signed, X509Certificate trustedRoot, Date date)
      throws ParsingException, ValidationException {
    Element root = root(sigFile);
    List<X509Certificate> intermediates = certificates(MustExist.UNENFORCED, root, "intermediates", "cert");
    X509Certificate signer = certificates(MustExist.EXACTLY_ONE, root, "certificate").get(0);
    byte[] signature = base64(contents(MustExist.EXACTLY_ONE, root, "value").get(0));
    if (trustedRoot == null) throw new ValidationException("The provided root certificate alias is invalid");
    validate(date, trustedRoot, intermediates, signer);
    try {
      Signature verifier = Signature.getInstance("SHA256withRSA");
      PublicKey key = signer.getPublicKey();
      verifier.initVerify(key);
      verifier.update(signed);
      if (!verifier.verify(signature)) throw new ValidationException("The signature is invalid");
    } catch (GeneralSecurityException e) {
      throw new ValidationException(e);
    }
  }

  private static Element root(byte[] xml) throws ParsingException {
    try {
      Element root = javax.xml.parsers.DocumentBuilderFactory.newInstance().newDocumentBuilder()
          .parse(new ByteArrayInputStream(xml)).getDocumentElement();
      root.normalize();
      return root;
    } catch (org.xml.sax.SAXException | javax.xml.parsers.ParserConfigurationException | java.io.IOException e) {
      throw new ParsingException(e);
    }
  }

  /** CertUtils.getXmlNodeContents: the texts at this path, without their white space. */
  private static List<String> contents(MustExist mustExist, Element root, String... tags) throws ParsingException {
    Element parent = root;
    for (int i = 0; i < tags.length - 1; i++) {
      List<Element> children = children(parent, tags[i]);
      if (children.isEmpty() && mustExist != MustExist.UNENFORCED || children.size() > 1) {
        throw new ParsingException("The XML file must contain exactly one path with the tag " + tags[i]);
      }
      if (children.isEmpty()) return new ArrayList<>();
      parent = children.get(0);
    }
    List<Element> leafs = children(parent, tags[tags.length - 1]);
    if (mustExist == MustExist.EXACTLY_ONE && leafs.size() != 1) {
      throw new ParsingException("The XML file must contain exactly one node with the path " + String.join("/", tags));
    }
    if (mustExist == MustExist.AT_LEAST_ONE && leafs.isEmpty()) {
      throw new ParsingException("The XML file must contain at least one node with the path " + String.join("/", tags));
    }
    List<String> out = new ArrayList<>();
    for (Element leaf : leafs) out.add(leaf.getTextContent().replaceAll("\\s", ""));
    return out;
  }

  private static List<Element> children(Element parent, String tag) {
    List<Element> out = new ArrayList<>();
    for (Node n = parent.getFirstChild(); n != null; n = n.getNextSibling()) {
      if (n.getNodeType() == Node.ELEMENT_NODE && n.getNodeName().equals(tag)) out.add((Element) n);
    }
    return out;
  }

  private static byte[] base64(String text) throws ParsingException {
    try {
      return Base64.getDecoder().decode(text);
    } catch (IllegalArgumentException e) {
      throw new ParsingException(e);
    }
  }

  private static List<X509Certificate> certificates(MustExist mustExist, Element root, String... tags)
      throws ParsingException {
    List<X509Certificate> out = new ArrayList<>();
    for (String text : contents(mustExist, root, tags)) {
      byte[] der = base64(text);
      try {
        out.add((X509Certificate) CertificateFactory.getInstance("X.509").generateCertificate(new ByteArrayInputStream(der)));
      } catch (CertificateException e) {
        throw new ParsingException(e);
      }
    }
    return out;
  }

  /** CertUtils.validateCert: a PKIX path from the leaf to the root, at the date (null: now). */
  private static CertPath validate(Date date, X509Certificate trustedRoot, List<X509Certificate> intermediates,
      X509Certificate leaf) throws ValidationException {
    try {
      List<X509Certificate> all = new ArrayList<>(intermediates);
      all.add(leaf);
      X509CertSelector selector = new X509CertSelector();
      selector.setCertificate(leaf);
      PKIXBuilderParameters params =
          new PKIXBuilderParameters(Collections.singleton(new TrustAnchor(trustedRoot, null)), selector);
      params.addCertStore(CertStore.getInstance("Collection", new CollectionCertStoreParameters(all)));
      params.setDate(date);
      params.setRevocationEnabled(false);
      CertPath path = CertPathBuilder.getInstance("PKIX").build(params).getCertPath();
      CertPathValidator.getInstance("PKIX").validate(path, params);
      return path;
    } catch (GeneralSecurityException e) {
      throw new ValidationException(e);
    }
  }
}
