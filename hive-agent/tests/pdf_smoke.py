"""Run as the agent inside the image with python3 -I - to check PDF tools."""

from pathlib import Path
import subprocess
import tempfile
from reportlab.pdfgen import canvas
from pypdf import PdfReader
import pdfplumber
import pytesseract
from pdf2image import convert_from_path

with tempfile.TemporaryDirectory() as td:
    pdf = str(Path(td) / "read.pdf")
    c = canvas.Canvas(pdf, pagesize=(410, 140))
    c.setFont("Helvetica", 28)
    c.drawString(28, 60, "Honey Bee 247")
    c.save()
    assert "Honey Bee 247" in PdfReader(pdf).pages[0].extract_text()
    with pdfplumber.open(pdf) as book:
        assert "Honey Bee 247" in book.pages[0].extract_text()
    assert b"Honey Bee 247" in subprocess.check_output(["pdftotext", pdf, "-"])
    subprocess.check_output(["qpdf", "--check", pdf])
    (page,) = convert_from_path(pdf, dpi=160)
    assert "Honey Bee 247" in pytesseract.image_to_string(page, config="--psm 7")
    print("PDF generation, text, structure, rasterization and English OCR passed")
